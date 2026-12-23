/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 userspace proof-of-concept client for GiuliaAudio /
 * GiuliaAudioUserClient (SM8650 ADSP + Dual SIA9177 speakers).
 *
 * Subcommands:
 *   info                              Query device info & active flags
 *   stats                             Query live playback counters
 *   stop                              Stop active stream & mute amps
 *   volume <gain_pct> [mask]          Update gain (0..50%) & mask (1=L,2=R,3=L+R)
 *   tone [hz] [ms] [gain_pct] [mask]  Play pure-integer 48 kHz stereo sine tone
 *   wav <path> [gain_pct] [mask]      Stream 48 kHz stereo 16-bit PCM WAV file
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-audio-cli.sh /path/to/new-output-dir
 */
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "giulia_audio_stream.h"

#ifndef kIOMainPortDefault
#define kIOMainPortDefault kIOMasterPortDefault
#endif

#define GA_CLI_DEFAULT_HZ      440u
#define GA_CLI_DEFAULT_MS      1000u
#define GA_CLI_DEFAULT_GAIN    GAST_CHIME_GAIN_PCT
#define GA_CLI_DEFAULT_MASK    GSPF_CH_MASK_STEREO
#define GA_CLI_MIN_HZ          100u
#define GA_CLI_MAX_HZ          4000u
#define GA_CLI_MIN_MS          20u
#define GA_CLI_MAX_MS          30000u
#define GA_CLI_FADE_FRAMES     240u   /* 5 ms linear fade-in/out @ 48 kHz */
#define GA_CLI_TONE_PEAK       32767u /* Full-scale; kernel bridge applies gain_pct & -12 dBFS cap */
#define GA_CLI_TARGET_BUF      4800u  /* 100 ms cushion in 300 ms kernel ring */
#define GA_CLI_POLL_US         10000u /* 10 ms pacing step */
#define GA_CLI_MAX_FULL_WAITS  200u   /* 2.0 s ring-full safety timeout */
#define GA_CLI_MAX_WAV_CHUNKS  128u

static volatile sig_atomic_t g_stop_requested = 0;

static void ga_cli_on_signal(int sig)
{
    (void)sig;
    g_stop_requested = 1;
}

static uint16_t ga_rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ga_rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int ga_parse_u32(const char *s, uint32_t min_v, uint32_t max_v, uint32_t *out)
{
    char *end = NULL;
    unsigned long val;

    if (!s || s[0] == '\0' || s[0] == '-' || !out) {
        return -1;
    }
    errno = 0;
    val = strtoul(s, &end, 0);
    if (errno != 0 || end == s || *end != '\0' || val < min_v || val > max_v) {
        return -1;
    }
    *out = (uint32_t)val;
    return 0;
}

static int ga_uc_get_info(io_connect_t conn, struct gast_uc_info_rsp *rsp_out)
{
    size_t out_len = sizeof(*rsp_out);
    kern_return_t kr;

    memset(rsp_out, 0, sizeof(*rsp_out));
    kr = IOConnectCallStructMethod(conn, GAST_SEL_GET_INFO,
                                   NULL, 0u, rsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*rsp_out)) {
        fprintf(stderr, "FAIL: GET_INFO kr=0x%x out=%zu\n", (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static int ga_uc_get_stats(io_connect_t conn, struct gast_uc_stats_rsp *rsp_out)
{
    size_t out_len = sizeof(*rsp_out);
    kern_return_t kr;

    memset(rsp_out, 0, sizeof(*rsp_out));
    kr = IOConnectCallStructMethod(conn, GAST_SEL_GET_STATS,
                                   NULL, 0u, rsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*rsp_out)) {
        fprintf(stderr, "FAIL: GET_STATS kr=0x%x out=%zu\n", (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static int ga_uc_stream_start(io_connect_t conn, uint32_t gain_pct, uint32_t ch_mask)
{
    struct gast_uc_start_req req;
    size_t out_len = 0u;
    kern_return_t kr;

    memset(&req, 0, sizeof(req));
    req.gain_pct = gain_pct;
    req.channel_mask = ch_mask;
    kr = IOConnectCallStructMethod(conn, GAST_SEL_STREAM_START,
                                   &req, sizeof(req), NULL, &out_len);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "FAIL: STREAM_START(gain=%u%%, mask=%u) kr=0x%x\n",
                (unsigned)gain_pct, (unsigned)ch_mask, (unsigned)kr);
        return -1;
    }
    return 0;
}

static int ga_uc_stream_stop(io_connect_t conn)
{
    size_t out_len = 0u;
    kern_return_t kr;

    kr = IOConnectCallStructMethod(conn, GAST_SEL_STREAM_STOP,
                                   NULL, 0u, NULL, &out_len);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "FAIL: STREAM_STOP kr=0x%x\n", (unsigned)kr);
        return -1;
    }
    return 0;
}

static int ga_uc_set_volume(io_connect_t conn, uint32_t gain_pct, uint32_t ch_mask)
{
    struct gast_uc_volume_req req;
    size_t out_len = 0u;
    kern_return_t kr;

    memset(&req, 0, sizeof(req));
    req.gain_pct = gain_pct;
    req.channel_mask = ch_mask;
    kr = IOConnectCallStructMethod(conn, GAST_SEL_SET_VOLUME,
                                   &req, sizeof(req), NULL, &out_len);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "FAIL: SET_VOLUME(gain=%u%%, mask=%u) kr=0x%x\n",
                (unsigned)gain_pct, (unsigned)ch_mask, (unsigned)kr);
        return -1;
    }
    return 0;
}

static kern_return_t ga_uc_push_pcm(io_connect_t conn, const uint8_t *pcm,
                                    uint32_t frames, struct gast_uc_push_rsp *rsp_out)
{
    struct gast_uc_push_req req;
    size_t out_len = sizeof(*rsp_out);
    kern_return_t kr;

    if (!pcm || frames == 0u || frames > GAST_PUSH_MAX_FRAMES || !rsp_out) {
        return kIOReturnBadArgument;
    }
    memset(&req, 0, sizeof(req));
    memset(rsp_out, 0, sizeof(*rsp_out));
    req.frames = frames;
    req.format = GAST_PUSH_FMT_S16LE;
    memcpy(req.pcm, pcm, (size_t)frames * GAST_RING_FRAME_BYTES);
    kr = IOConnectCallStructMethod(conn, GAST_SEL_PUSH_PCM,
                                   &req, sizeof(req), rsp_out, &out_len);
    if (kr == KERN_SUCCESS && out_len != sizeof(*rsp_out)) {
        return kIOReturnError;
    }
    return kr;
}

static void ga_print_flags(uint32_t flags)
{
    printf("0x%x[%s%s%s%s%s%s]",
           (unsigned)flags,
           (flags & GAST_FLAG_ADSP_RUNNING) ? "ADSP " : "",
           (flags & GAST_FLAG_SPF_READY)    ? "SPF "  : "",
           (flags & GAST_FLAG_STREAM_OPEN)  ? "OPEN " : "",
           (flags & GAST_FLAG_AMP_UNMUTED)  ? "AMP "  : "",
           (flags & GAST_FLAG_FAULTED)      ? "FAULT ": "",
           (flags & GAST_FLAG_DMA_PINNED)   ? "PIN"   : "");
}

static void ga_print_info(const struct gast_uc_info_rsp *info)
{
    printf("giulia-audio-cli: abi=%u rate=%u ch=%u bits=%u period=%u ring=%u shm=%u "
           "max_gain=%u%% gain=%u%% mask=%u automute=%ums flags=",
           (unsigned)info->abi_version,
           (unsigned)info->sample_rate,
           (unsigned)info->channels,
           (unsigned)info->bits_per_sample,
           (unsigned)info->period_frames,
           (unsigned)info->ring_frames,
           (unsigned)info->ring_shm_bytes,
           (unsigned)info->max_gain_pct,
           (unsigned)info->gain_pct,
           (unsigned)info->channel_mask,
           (unsigned)info->silence_automute_ms);
    ga_print_flags(info->active_flags);
    printf(" smmu_cb=%u smmu_fsr=0x%x played=%llu underruns=%llu last_err=%d\n",
           (unsigned)info->smmu_cb,
           (unsigned)info->smmu_fsr,
           (unsigned long long)info->frames_played,
           (unsigned long long)info->underruns,
           (int)info->last_error);
}

static void ga_print_stats(const struct gast_uc_stats_rsp *st)
{
    printf("giulia-audio-cli: stats played=%llu bufs=%llu underruns=%llu overruns=%llu "
           "silence=%ums gain=%u%% mask=%u flags=",
           (unsigned long long)st->frames_played,
           (unsigned long long)st->bufs_completed,
           (unsigned long long)st->underruns,
           (unsigned long long)st->overruns,
           (unsigned)st->silence_ms,
           (unsigned)st->gain_pct,
           (unsigned)st->channel_mask);
    ga_print_flags(st->active_flags);
    printf(" smmu_cb=%u smmu_fsr=0x%x last_err=%d\n",
           (unsigned)st->smmu_cb,
           (unsigned)st->smmu_fsr,
           (int)st->last_error);
}

static int ga_push_paced(io_connect_t conn, const uint8_t *pcm, uint32_t frames,
                         uint32_t *last_buffered_out)
{
    uint32_t offset = 0u;
    uint32_t full_waits = 0u;

    while (offset < frames && !g_stop_requested) {
        struct gast_uc_push_rsp rsp;
        uint32_t chunk = frames - offset;
        kern_return_t kr;

        if (chunk > GAST_PUSH_MAX_FRAMES) {
            chunk = GAST_PUSH_MAX_FRAMES;
        }
        kr = ga_uc_push_pcm(conn, pcm + (size_t)offset * GAST_RING_FRAME_BYTES, chunk, &rsp);
        if (kr == kIOReturnNoSpace) {
            if (++full_waits > GA_CLI_MAX_FULL_WAITS) {
                fprintf(stderr, "FAIL: ring stayed full for >2s\n");
                return -1;
            }
            usleep(GA_CLI_POLL_US);
            continue;
        }
        if (kr != KERN_SUCCESS) {
            fprintf(stderr, "FAIL: PUSH_PCM(%u) kr=0x%x\n", (unsigned)chunk, (unsigned)kr);
            return -1;
        }
        full_waits = 0u;
        if (last_buffered_out) {
            *last_buffered_out = rsp.frames_buffered;
        }
        if (rsp.frames_written == 0u) {
            usleep(GA_CLI_POLL_US);
            continue;
        }
        offset += rsp.frames_written;
        if (rsp.frames_buffered >= GA_CLI_TARGET_BUF) {
            usleep(GA_CLI_POLL_US * 2u);
        }
    }
    return 0;
}

static void ga_wait_drain(io_connect_t conn, uint32_t last_buffered)
{
    uint32_t wait_ms = (uint32_t)(((uint64_t)last_buffered * 1000ULL) / GAST_RING_SAMPLE_RATE) + 120u;
    uint32_t elapsed_ms = 0u;
    struct gast_uc_stats_rsp st;

    if (wait_ms > 600u) {
        wait_ms = 600u;
    }
    while (elapsed_ms < wait_ms && !g_stop_requested) {
        usleep(GA_CLI_POLL_US * 2u);
        elapsed_ms += 20u;
        if (elapsed_ms >= 100u && ga_uc_get_stats(conn, &st) == 0 && st.silence_ms >= 40u) {
            break;
        }
    }
}

static int ga_cmd_tone(io_connect_t conn, int argc, char **argv)
{
    uint32_t hz = GA_CLI_DEFAULT_HZ;
    uint32_t ms = GA_CLI_DEFAULT_MS;
    uint32_t gain = GA_CLI_DEFAULT_GAIN;
    uint32_t mask = GA_CLI_DEFAULT_MASK;
    uint32_t total_frames;
    uint32_t phase = 0u;
    uint32_t step;
    uint32_t pos = 0u;
    uint32_t last_buffered = 0u;
    uint8_t pcm[GAST_PUSH_MAX_BYTES];
    struct gast_uc_stats_rsp st;
    int rc = 1;

    if (argc >= 1 && ga_parse_u32(argv[0], GA_CLI_MIN_HZ, GA_CLI_MAX_HZ, &hz) != 0) {
        fprintf(stderr, "FAIL: invalid hz (expected %u..%u)\n", GA_CLI_MIN_HZ, GA_CLI_MAX_HZ);
        return 2;
    }
    if (argc >= 2 && ga_parse_u32(argv[1], GA_CLI_MIN_MS, GA_CLI_MAX_MS, &ms) != 0) {
        fprintf(stderr, "FAIL: invalid ms (expected %u..%u)\n", GA_CLI_MIN_MS, GA_CLI_MAX_MS);
        return 2;
    }
    if (argc >= 3 && ga_parse_u32(argv[2], 0u, GAST_MAX_GAIN_PCT, &gain) != 0) {
        fprintf(stderr, "FAIL: invalid gain_pct (expected 0..%u)\n", GAST_MAX_GAIN_PCT);
        return 2;
    }
    if (argc >= 4 && ga_parse_u32(argv[3], 1u, GSPF_CH_MASK_STEREO, &mask) != 0) {
        fprintf(stderr, "FAIL: invalid mask (expected 1=L, 2=R, 3=L+R)\n");
        return 2;
    }

    total_frames = (uint32_t)(((uint64_t)ms * GAST_RING_SAMPLE_RATE) / 1000ULL);
    step = gast_phase_step_48k(hz);
    printf("giulia-audio-cli: tone hz=%u ms=%u frames=%u gain=%u%% mask=%u\n",
           (unsigned)hz, (unsigned)ms, (unsigned)total_frames, (unsigned)gain, (unsigned)mask);

    if (ga_uc_stream_start(conn, gain, mask) != 0) {
        return 1;
    }

    rc = 0;
    while (pos < total_frames && !g_stop_requested) {
        uint32_t chunk = total_frames - pos;
        uint32_t i;

        if (chunk > GAST_PUSH_MAX_FRAMES) {
            chunk = GAST_PUSH_MAX_FRAMES;
        }
        for (i = 0u; i < chunk; i++) {
            uint32_t frame_idx = pos + i;
            int32_t q15 = (int32_t)gspf_q15_sin_phase(phase);
            int32_t sample = (q15 * (int32_t)GA_CLI_TONE_PEAK) / 32767;
            uint32_t dist_end = (total_frames - 1u) - frame_idx;
            uint32_t env = GA_CLI_FADE_FRAMES;
            uint16_t s16;

            if (frame_idx < env) {
                env = frame_idx;
            }
            if (dist_end < env) {
                env = dist_end;
            }
            if (env < GA_CLI_FADE_FRAMES) {
                sample = (sample * (int32_t)env) / (int32_t)GA_CLI_FADE_FRAMES;
            }
            if (sample > 32767) sample = 32767;
            if (sample < -32767) sample = -32767;
            s16 = (uint16_t)(int16_t)sample;
            gspf_put16(pcm + (size_t)i * 4u, (mask & GSPF_CH_MASK_LEFT) ? s16 : 0u);
            gspf_put16(pcm + (size_t)i * 4u + 2u, (mask & GSPF_CH_MASK_RIGHT) ? s16 : 0u);
            phase += step;
        }
        if (ga_push_paced(conn, pcm, chunk, &last_buffered) != 0) {
            rc = 1;
            break;
        }
        pos += chunk;
    }

    if (rc == 0 && !g_stop_requested) {
        ga_wait_drain(conn, last_buffered);
    }
    if (ga_uc_get_stats(conn, &st) == 0) {
        ga_print_stats(&st);
    }
    if (ga_uc_stream_stop(conn) != 0) {
        rc = 1;
    }
    return rc;
}

static int ga_open_wav_s16le_48k_stereo(const char *path, FILE **fp_out, uint32_t *data_bytes_out)
{
    FILE *fp = NULL;
    uint8_t hdr[12];
    int have_fmt = 0;
    int have_data = 0;
    uint32_t data_bytes = 0u;
    uint32_t chunks;

    fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "FAIL: open %s: %s\n", path, strerror(errno));
        return -1;
    }
    if (fread(hdr, 1u, sizeof(hdr), fp) != sizeof(hdr) ||
        memcmp(hdr, "RIFF", 4u) != 0 || memcmp(hdr + 8u, "WAVE", 4u) != 0) {
        fprintf(stderr, "FAIL: %s is not a RIFF/WAVE file\n", path);
        fclose(fp);
        return -1;
    }

    for (chunks = 0u; chunks < GA_CLI_MAX_WAV_CHUNKS; chunks++) {
        uint8_t chdr[8];
        uint32_t csize;

        if (fread(chdr, 1u, sizeof(chdr), fp) != sizeof(chdr)) {
            break;
        }
        csize = ga_rd_le32(chdr + 4u);
        if (memcmp(chdr, "fmt ", 4u) == 0) {
            uint8_t fmt[16];
            uint16_t audio_fmt, channels, block_align, bits;
            uint32_t sample_rate;
            uint32_t extra;

            if (csize < sizeof(fmt) || fread(fmt, 1u, sizeof(fmt), fp) != sizeof(fmt)) {
                fprintf(stderr, "FAIL: truncated WAV fmt chunk\n");
                fclose(fp);
                return -1;
            }
            audio_fmt = ga_rd_le16(fmt + 0u);
            channels = ga_rd_le16(fmt + 2u);
            sample_rate = ga_rd_le32(fmt + 4u);
            block_align = ga_rd_le16(fmt + 12u);
            bits = ga_rd_le16(fmt + 14u);
            if (audio_fmt != 1u || channels != GAST_RING_CHANNELS ||
                sample_rate != GAST_RING_SAMPLE_RATE || bits != GAST_RING_BITS ||
                block_align != GAST_RING_FRAME_BYTES) {
                fprintf(stderr, "FAIL: WAV must be PCM 48kHz stereo S16LE "
                        "(got fmt=%u rate=%u ch=%u bits=%u align=%u)\n",
                        (unsigned)audio_fmt, (unsigned)sample_rate, (unsigned)channels,
                        (unsigned)bits, (unsigned)block_align);
                fclose(fp);
                return -1;
            }
            extra = (csize - (uint32_t)sizeof(fmt)) + (csize & 1u);
            if (extra > 0u && fseek(fp, (long)extra, SEEK_CUR) != 0) {
                fprintf(stderr, "FAIL: seek past WAV fmt chunk failed\n");
                fclose(fp);
                return -1;
            }
            have_fmt = 1;
        } else if (memcmp(chdr, "data", 4u) == 0) {
            if (!have_fmt) {
                fprintf(stderr, "FAIL: WAV data chunk appeared before fmt chunk\n");
                fclose(fp);
                return -1;
            }
            data_bytes = csize;
            have_data = 1;
            break;
        } else {
            uint64_t skip = (uint64_t)csize + (uint64_t)(csize & 1u);
            if (skip > (uint64_t)LONG_MAX || fseek(fp, (long)skip, SEEK_CUR) != 0) {
                fprintf(stderr, "FAIL: seek past WAV chunk failed\n");
                fclose(fp);
                return -1;
            }
        }
    }

    if (!have_fmt || !have_data || data_bytes < GAST_RING_FRAME_BYTES) {
        fprintf(stderr, "FAIL: WAV missing valid fmt/data chunks\n");
        fclose(fp);
        return -1;
    }
    *fp_out = fp;
    *data_bytes_out = data_bytes;
    return 0;
}

static int ga_cmd_wav(io_connect_t conn, int argc, char **argv)
{
    const char *path;
    uint32_t gain = GA_CLI_DEFAULT_GAIN;
    uint32_t mask = GA_CLI_DEFAULT_MASK;
    FILE *fp = NULL;
    uint32_t data_bytes = 0u;
    uint32_t rem_frames;
    uint32_t last_buffered = 0u;
    uint8_t pcm[GAST_PUSH_MAX_BYTES];
    struct gast_uc_stats_rsp st;
    int rc = 1;

    if (argc < 1) {
        fprintf(stderr, "FAIL: wav requires <path>\n");
        return 2;
    }
    path = argv[0];
    if (argc >= 2 && ga_parse_u32(argv[1], 0u, GAST_MAX_GAIN_PCT, &gain) != 0) {
        fprintf(stderr, "FAIL: invalid gain_pct (expected 0..%u)\n", GAST_MAX_GAIN_PCT);
        return 2;
    }
    if (argc >= 3 && ga_parse_u32(argv[2], 1u, GSPF_CH_MASK_STEREO, &mask) != 0) {
        fprintf(stderr, "FAIL: invalid mask (expected 1=L, 2=R, 3=L+R)\n");
        return 2;
    }
    if (ga_open_wav_s16le_48k_stereo(path, &fp, &data_bytes) != 0) {
        return 1;
    }

    rem_frames = data_bytes / GAST_RING_FRAME_BYTES;
    printf("giulia-audio-cli: wav path=%s frames=%u (%ums) gain=%u%% mask=%u\n",
           path, (unsigned)rem_frames,
           (unsigned)(((uint64_t)rem_frames * 1000ULL) / GAST_RING_SAMPLE_RATE),
           (unsigned)gain, (unsigned)mask);

    if (ga_uc_stream_start(conn, gain, mask) != 0) {
        fclose(fp);
        return 1;
    }

    rc = 0;
    while (rem_frames > 0u && !g_stop_requested) {
        uint32_t want = rem_frames > GAST_PUSH_MAX_FRAMES ? GAST_PUSH_MAX_FRAMES : rem_frames;
        size_t got_bytes = fread(pcm, 1u, (size_t)want * GAST_RING_FRAME_BYTES, fp);
        uint32_t got_frames = (uint32_t)(got_bytes / GAST_RING_FRAME_BYTES);

        if (got_frames == 0u) {
            break;
        }
        if (ga_push_paced(conn, pcm, got_frames, &last_buffered) != 0) {
            rc = 1;
            break;
        }
        rem_frames -= got_frames;
    }
    fclose(fp);

    if (rc == 0 && !g_stop_requested) {
        ga_wait_drain(conn, last_buffered);
    }
    if (ga_uc_get_stats(conn, &st) == 0) {
        ga_print_stats(&st);
    }
    if (ga_uc_stream_stop(conn) != 0) {
        rc = 1;
    }
    return rc;
}

static void ga_usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s <command> [args]\n"
            "  info\n"
            "  stats\n"
            "  stop\n"
            "  volume <gain_pct> [mask]\n"
            "  tone [hz] [ms] [gain_pct] [mask]\n"
            "  wav <path> [gain_pct] [mask]\n",
            prog);
}

int main(int argc, char **argv)
{
    io_service_t svc = IO_OBJECT_NULL;
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr;
    const char *cmd;
    int rc = 1;

    if (argc < 2) {
        ga_usage(argv[0]);
        return 2;
    }
    cmd = argv[1];

    (void)signal(SIGINT, ga_cli_on_signal);
    (void)signal(SIGTERM, ga_cli_on_signal);

    svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("GiuliaAudio"));
    if (svc == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: GiuliaAudio service not found\n");
        return 1;
    }
    kr = IOServiceOpen(svc, mach_task_self(), 0u, &conn);
    (void)IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || conn == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: IOServiceOpen(GiuliaAudio) kr=0x%x\n", (unsigned)kr);
        return 1;
    }

    if (strcmp(cmd, "info") == 0) {
        struct gast_uc_info_rsp info;
        if (ga_uc_get_info(conn, &info) == 0) {
            ga_print_info(&info);
            rc = 0;
        }
    } else if (strcmp(cmd, "stats") == 0) {
        struct gast_uc_stats_rsp st;
        if (ga_uc_get_stats(conn, &st) == 0) {
            ga_print_stats(&st);
            rc = 0;
        }
    } else if (strcmp(cmd, "stop") == 0) {
        if (ga_uc_stream_stop(conn) == 0) {
            printf("giulia-audio-cli: stopped\n");
            rc = 0;
        }
    } else if (strcmp(cmd, "volume") == 0) {
        uint32_t gain = 0u;
        uint32_t mask = GA_CLI_DEFAULT_MASK;
        if (argc < 3 ||
            ga_parse_u32(argv[2], 0u, GAST_MAX_GAIN_PCT, &gain) != 0 ||
            (argc >= 4 && ga_parse_u32(argv[3], 1u, GSPF_CH_MASK_STEREO, &mask) != 0)) {
            fprintf(stderr, "FAIL: volume requires <0..%u> [1..3]\n", GAST_MAX_GAIN_PCT);
            rc = 2;
        } else if (ga_uc_set_volume(conn, gain, mask) == 0) {
            printf("giulia-audio-cli: volume=%u%% mask=%u\n", (unsigned)gain, (unsigned)mask);
            rc = 0;
        }
    } else if (strcmp(cmd, "tone") == 0) {
        rc = ga_cmd_tone(conn, argc - 2, argv + 2);
    } else if (strcmp(cmd, "wav") == 0) {
        rc = ga_cmd_wav(conn, argc - 2, argv + 2);
    } else {
        ga_usage(argv[0]);
        rc = 2;
    }

    (void)IOServiceClose(conn);
    return rc;
}
