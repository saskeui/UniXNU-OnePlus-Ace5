/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 userspace CLI for GiuliaVPU / GiuliaVPUUserClient
 * (SM8650 Iris VPU v3.3 H.264/HEVC hardware video decoder).
 *
 * Subcommands:
 *   (none) | info  : query GVU_SEL_GET_CAPS and print hardware/firmware capabilities
 *   stats          : query GVU_SEL_GET_STATS (decoded frames, bytes, timing, errors)
 *   open [flags] [w h]
 *                  : open & cleanly close a test session (default H.264 NV12 320x240)
 *   open-hevc [w h]: open & close a test HEVC NV12 session (default 320x240)
 *   open-p010 [w h]: open & close a test HEVC P010 session (default 320x240)
 *   decode <h264|hevc> <input.annexb> [output.nv12] [w h]
 *                  : hardware-decode one Annex-B frame via shared memory & report Y stats
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-vpu-cli.sh /path/to/new-output-dir
 */
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "giulia_vpu_uabi.h"

#ifndef GVU_MEM_TYPE_INPUT
#define GVU_MEM_TYPE_INPUT      0u
#endif
#ifndef GVU_MEM_TYPE_OUTPUT
#define GVU_MEM_TYPE_OUTPUT     1u
#endif
#ifndef GVU_SHM_IN_BYTES
#define GVU_SHM_IN_BYTES        GVU_MAX_BITSTREAM_BYTES
#endif

static void usage(FILE *out, const char *argv0)
{
    const char *prog = (argv0 && argv0[0] != '\0') ? argv0 : "giulia-vpu-cli";
    fprintf(out,
            "usage: %s <subcommand> [args...]\n"
            "  info                query Iris VPU v3.3 capabilities & firmware version (default)\n"
            "  stats               query cumulative hardware decode counters\n"
            "  open [--codec h264|hevc] [--pixfmt nv12|p010] [w h]\n"
            "                      open & close a test decode session (default H.264 NV12 320x240)\n"
            "  open-hevc [w h]     open & close a test HEVC NV12 session (default 320x240)\n"
            "  open-p010 [w h]     open & close a test HEVC P010 session (default 320x240)\n"
            "  decode <h264|hevc> <input.annexb> [output.nv12] [w h]\n"
            "                      hardware-decode one Annex-B frame via shared memory\n",
            prog);
}

static const char *codec_name(uint32_t codec)
{
    switch (codec) {
    case GVU_CODEC_H264: return "h264";
    case GVU_CODEC_HEVC: return "hevc";
    default: return "unknown";
    }
}

static const char *pixfmt_name(uint32_t pixfmt)
{
    switch (pixfmt) {
    case GVU_PIXFMT_NV12: return "nv12";
    case GVU_PIXFMT_P010: return "p010";
    default: return "unknown";
    }
}

static int parse_codec(const char *s, uint32_t *out)
{
    if (!s || !out)
        return -1;
    if (strcmp(s, "h264") == 0 || strcmp(s, "H264") == 0) {
        *out = GVU_CODEC_H264;
        return 0;
    }
    if (strcmp(s, "hevc") == 0 || strcmp(s, "HEVC") == 0 || strcmp(s, "h265") == 0) {
        *out = GVU_CODEC_HEVC;
        return 0;
    }
    return -1;
}

static int parse_pixfmt(const char *s, uint32_t *out)
{
    if (!s || !out)
        return -1;
    if (strcmp(s, "nv12") == 0 || strcmp(s, "NV12") == 0) {
        *out = GVU_PIXFMT_NV12;
        return 0;
    }
    if (strcmp(s, "p010") == 0 || strcmp(s, "P010") == 0) {
        *out = GVU_PIXFMT_P010;
        return 0;
    }
    return -1;
}

static int parse_u32(const char *s, uint32_t *out)
{
    char *end = NULL;
    unsigned long v;

    if (!s || !out || s[0] == '\0' || s[0] == '-' || s[0] == '+')
        return -1;
    errno = 0;
    v = strtoul(s, &end, 10);
    if (errno != 0 || !end || *end != '\0' || v > (unsigned long)UINT32_MAX)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

static uint32_t crc32_ieee_step(uint32_t crc, uint8_t byte)
{
    uint32_t b;
    crc ^= (uint32_t)byte;
    for (b = 0u; b < 8u; ++b) {
        uint32_t mask = (uint32_t)(0u - (crc & 1u));
        crc = (crc >> 1u) ^ (UINT32_C(0xedb88320) & mask);
    }
    return crc;
}

static int read_bitstream_file(const char *path, uint8_t **buf_out, size_t *len_out)
{
    FILE *fp;
    uint8_t *buf;
    size_t total = 0u;
    size_t cap = (size_t)GVU_SHM_IN_BYTES + 1u;

    *buf_out = NULL;
    *len_out = 0u;

    fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "FAIL: open input '%s' errno=%d (%s)\n",
                path, errno, strerror(errno));
        return -1;
    }

    buf = (uint8_t *)malloc(cap);
    if (!buf) {
        fprintf(stderr, "FAIL: malloc(%zu) failed\n", cap);
        (void)fclose(fp);
        return -1;
    }

    while (total < cap) {
        size_t n = fread(buf + total, 1u, cap - total, fp);
        total += n;
        if (n == 0u) {
            if (ferror(fp)) {
                fprintf(stderr, "FAIL: read input '%s' errno=%d (%s)\n",
                        path, errno, strerror(errno));
                free(buf);
                (void)fclose(fp);
                return -1;
            }
            break;
        }
    }
    (void)fclose(fp);

    if (total == 0u) {
        fprintf(stderr, "FAIL: input bitstream '%s' is empty\n", path);
        free(buf);
        return -1;
    }
    if (total > (size_t)GVU_SHM_IN_BYTES) {
        fprintf(stderr, "FAIL: input bitstream '%s' exceeds %u byte limit\n",
                path, (unsigned)GVU_SHM_IN_BYTES);
        free(buf);
        return -1;
    }

    *buf_out = buf;
    *len_out = total;
    return 0;
}

static int write_output_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *fp = fopen(path, "wb");
    size_t written = 0u;

    if (!fp) {
        fprintf(stderr, "FAIL: open output '%s' errno=%d (%s)\n",
                path, errno, strerror(errno));
        return -1;
    }
    while (written < len) {
        size_t n = fwrite(data + written, 1u, len - written, fp);
        if (n == 0u) {
            fprintf(stderr, "FAIL: write output '%s' wrote %zu/%zu bytes errno=%d (%s)\n",
                    path, written, len, errno, strerror(errno));
            (void)fclose(fp);
            return -1;
        }
        written += n;
    }
    if (fflush(fp) != 0 || fclose(fp) != 0) {
        fprintf(stderr, "FAIL: close output '%s' errno=%d (%s)\n",
                path, errno, strerror(errno));
        return -1;
    }
    return 0;
}

static void compute_y_plane_stats(const uint8_t *buf, size_t buf_bytes,
                                  uint32_t width, uint32_t height, uint32_t stride_y,
                                  uint32_t *nz_out, uint32_t *y_min_out,
                                  uint32_t *y_avg_out, uint32_t *y_max_out,
                                  uint32_t *crc32_out)
{
    uint32_t crc = UINT32_C(0xffffffff);
    uint32_t nz = 0u;
    uint32_t y_min = 255u;
    uint32_t y_max = 0u;
    uint64_t y_sum = 0u;
    uint64_t y_cnt = 0u;
    uint32_t row;
    uint32_t col;

    if (buf && buf_bytes > 0u && stride_y > 0u) {
        for (row = 0u; row < height; ++row) {
            size_t row_off = (size_t)row * (size_t)stride_y;
            if (row_off >= buf_bytes)
                break;
            for (col = 0u; col < width && row_off + (size_t)col < buf_bytes; ++col) {
                uint8_t v = buf[row_off + (size_t)col];
                crc = crc32_ieee_step(crc, v);
                if (v != 0u)
                    nz++;
                if ((uint32_t)v < y_min)
                    y_min = (uint32_t)v;
                if ((uint32_t)v > y_max)
                    y_max = (uint32_t)v;
                y_sum += (uint64_t)v;
                y_cnt++;
            }
        }
    }

    if (y_cnt > 0u) {
        *nz_out = nz;
        *y_min_out = y_min;
        *y_avg_out = (uint32_t)(y_sum / y_cnt);
        *y_max_out = y_max;
        *crc32_out = crc ^ UINT32_C(0xffffffff);
    } else {
        *nz_out = 0u;
        *y_min_out = 0u;
        *y_avg_out = 0u;
        *y_max_out = 0u;
        *crc32_out = 0u;
    }
}

static int cmd_info(io_connect_t conn)
{
    struct gvu_caps_rsp rsp;
    size_t out_len = sizeof(rsp);
    kern_return_t kr;

    memset(&rsp, 0, sizeof(rsp));
    kr = IOConnectCallStructMethod(conn, GVU_SEL_GET_CAPS,
                                   NULL, 0u, &rsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(rsp)) {
        fprintf(stderr, "FAIL: GVU_SEL_GET_CAPS kr=0x%x out=%zu\n",
                (unsigned)kr, out_len);
        return 1;
    }
    rsp.fw_version[sizeof(rsp.fw_version) - 1u] = '\0';
    printf("giulia-vpu-cli info:\n");
    printf("  abi_version     = %u\n", (unsigned)rsp.abi_version);
    printf("  hw_version      = 0x%08x\n", (unsigned)rsp.hw_version);
    printf("  caps_flags      = 0x%08x (h264=%u hevc=%u nv12=%u p010=%u smmu=%u pas=%u)\n",
           (unsigned)rsp.caps_flags,
           (unsigned)((rsp.caps_flags & GVU_CAP_H264_DEC) != 0u),
           (unsigned)((rsp.caps_flags & GVU_CAP_HEVC_DEC) != 0u),
           (unsigned)((rsp.caps_flags & GVU_CAP_NV12_OUT) != 0u),
           (unsigned)((rsp.caps_flags & GVU_CAP_P010_OUT) != 0u),
           (unsigned)((rsp.caps_flags & GVU_CAP_SMMU_CB68) != 0u),
           (unsigned)((rsp.caps_flags & GVU_CAP_PAS_ONLINE) != 0u));
    printf("  max_resolution  = %ux%u\n", (unsigned)rsp.max_width, (unsigned)rsp.max_height);
    printf("  sessions        = %u/%u\n",
           (unsigned)rsp.active_sessions, (unsigned)rsp.max_sessions);
    printf("  fw_version      = %s\n", rsp.fw_version[0] ? rsp.fw_version : "-");
    return 0;
}

static int cmd_stats(io_connect_t conn)
{
    struct gvu_stats_rsp rsp;
    size_t out_len = sizeof(rsp);
    kern_return_t kr;

    memset(&rsp, 0, sizeof(rsp));
    kr = IOConnectCallStructMethod(conn, GVU_SEL_GET_STATS,
                                   NULL, 0u, &rsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(rsp)) {
        fprintf(stderr, "FAIL: GVU_SEL_GET_STATS kr=0x%x out=%zu\n",
                (unsigned)kr, out_len);
        return 1;
    }
    printf("giulia-vpu-cli stats:\n");
    printf("  frames_decoded  = %llu\n", (unsigned long long)rsp.frames_decoded);
    printf("  bytes_in        = %llu\n", (unsigned long long)rsp.bytes_in);
    printf("  bytes_out       = %llu\n", (unsigned long long)rsp.bytes_out);
    printf("  total_decode_us = %llu\n", (unsigned long long)rsp.total_decode_us);
    printf("  hfi_errors      = %u\n", (unsigned)rsp.hfi_errors);
    printf("  pas_boots       = %u\n", (unsigned)rsp.pas_boots);
    printf("  smmu_attaches   = %u\n", (unsigned)rsp.smmu_attaches);
    return 0;
}

static int cmd_open_close(io_connect_t conn, uint32_t codec, uint32_t pixfmt,
                          uint32_t width, uint32_t height)
{
    struct gvu_session_open_req oreq;
    struct gvu_session_open_rsp orsp;
    struct gvu_session_close_req creq;
    struct gvu_session_close_rsp crsp;
    size_t out_len;
    kern_return_t kr;

    memset(&oreq, 0, sizeof(oreq));
    memset(&orsp, 0, sizeof(orsp));
    oreq.codec = codec;
    oreq.pixfmt = pixfmt;
    oreq.width = width;
    oreq.height = height;
    if (gvu_validate_open_req(&oreq) != GVU_OK) {
        fprintf(stderr, "FAIL: invalid session params codec=%s pixfmt=%s %ux%u\n",
                codec_name(codec), pixfmt_name(pixfmt),
                (unsigned)width, (unsigned)height);
        return 2;
    }

    out_len = sizeof(orsp);
    kr = IOConnectCallStructMethod(conn, GVU_SEL_SESSION_OPEN,
                                   &oreq, sizeof(oreq), &orsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(orsp) || orsp.status != GVU_OK) {
        fprintf(stderr, "FAIL: SESSION_OPEN kr=0x%x status=%d\n",
                (unsigned)kr, (int)orsp.status);
        return 1;
    }
    printf("PASS: open sid=%u out=%ux%u stride=%u/%u bytes=%u min_bufs=%u\n",
           (unsigned)orsp.session_id,
           (unsigned)orsp.out_width, (unsigned)orsp.out_height,
           (unsigned)orsp.out_stride_y, (unsigned)orsp.out_stride_uv,
           (unsigned)orsp.out_total_bytes, (unsigned)orsp.min_output_bufs);

    memset(&creq, 0, sizeof(creq));
    memset(&crsp, 0, sizeof(crsp));
    creq.session_id = orsp.session_id;
    out_len = sizeof(crsp);
    kr = IOConnectCallStructMethod(conn, GVU_SEL_SESSION_CLOSE,
                                   &creq, sizeof(creq), &crsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(crsp) || crsp.status != GVU_OK) {
        fprintf(stderr, "FAIL: SESSION_CLOSE kr=0x%x status=%d\n",
                (unsigned)kr, (int)crsp.status);
        return 1;
    }
    printf("PASS: close sid=%u\n", (unsigned)orsp.session_id);
    return 0;
}

static int cmd_decode(io_connect_t conn, uint32_t codec, uint32_t pixfmt,
                      const char *in_path, const char *out_path,
                      uint32_t width, uint32_t height)
{
    uint8_t *in_buf = NULL;
    size_t in_len = 0u;
    struct gvu_session_open_req oreq;
    struct gvu_session_open_rsp orsp;
    struct gvu_decode_frame_req dreq;
    struct gvu_decode_frame_rsp drsp;
    mach_vm_address_t in_addr = 0u;
    mach_vm_size_t in_size = 0u;
    mach_vm_address_t out_addr = 0u;
    mach_vm_size_t out_size = 0u;
    uint32_t session_id = 0u;
    size_t out_len;
    kern_return_t kr;
    uint32_t dec_w, dec_h, stride_y, stride_uv;
    uint32_t nz = 0u, y_min = 0u, y_avg = 0u, y_max = 0u, y_crc32 = 0u;
    const uint8_t *out_ptr;
    int rc = 1;

    memset(&oreq, 0, sizeof(oreq));
    memset(&orsp, 0, sizeof(orsp));
    oreq.codec = codec;
    oreq.pixfmt = pixfmt;
    oreq.width = width;
    oreq.height = height;
    if (gvu_validate_open_req(&oreq) != GVU_OK) {
        fprintf(stderr, "FAIL: invalid decode params codec=%s pixfmt=%s %ux%u\n",
                codec_name(codec), pixfmt_name(pixfmt),
                (unsigned)width, (unsigned)height);
        return 2;
    }

    if (read_bitstream_file(in_path, &in_buf, &in_len) != 0)
        return 1;

    out_len = sizeof(orsp);
    kr = IOConnectCallStructMethod(conn, GVU_SEL_SESSION_OPEN,
                                   &oreq, sizeof(oreq), &orsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(orsp) ||
        orsp.status != GVU_OK || orsp.session_id == 0u) {
        if (out_len == sizeof(orsp) && orsp.status == GVU_OK && orsp.session_id != 0u)
            session_id = orsp.session_id;
        fprintf(stderr, "FAIL: SESSION_OPEN kr=0x%x status=%d\n",
                (unsigned)kr, (int)orsp.status);
        goto cleanup;
    }
    session_id = orsp.session_id;

    kr = IOConnectMapMemory64(conn, GVU_MEM_TYPE_INPUT, mach_task_self(),
                              &in_addr, &in_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || in_addr == 0u || in_size < (mach_vm_size_t)in_len) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(in) kr=0x%x size=%llu need=%zu\n",
                (unsigned)kr, (unsigned long long)in_size, in_len);
        goto cleanup;
    }

    kr = IOConnectMapMemory64(conn, GVU_MEM_TYPE_OUTPUT, mach_task_self(),
                              &out_addr, &out_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || out_addr == 0u ||
        out_size < (mach_vm_size_t)orsp.out_total_bytes) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(out) kr=0x%x size=%llu need=%u\n",
                (unsigned)kr, (unsigned long long)out_size,
                (unsigned)orsp.out_total_bytes);
        goto cleanup;
    }

    memcpy((void *)(uintptr_t)in_addr, in_buf, in_len);
    memset(&dreq, 0, sizeof(dreq));
    memset(&drsp, 0, sizeof(drsp));
    dreq.session_id = session_id;
    dreq.in_offset = 0u;
    dreq.in_bytes = (uint32_t)in_len;
    dreq.out_offset = 0u;
    dreq.out_cap_bytes = orsp.out_total_bytes;
    dreq.flags = GVU_DEC_FLAG_KEYFRAME;
    dreq.pts_us = 0u;

    out_len = sizeof(drsp);
    kr = IOConnectCallStructMethod(conn, GVU_SEL_DECODE_FRAME,
                                   &dreq, sizeof(dreq), &drsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(drsp) || drsp.status != GVU_OK) {
        fprintf(stderr, "FAIL: DECODE_FRAME kr=0x%x status=%d\n",
                (unsigned)kr, (int)drsp.status);
        goto cleanup;
    }
    if ((mach_vm_size_t)drsp.bytes_written > out_size) {
        fprintf(stderr, "FAIL: DECODE_FRAME bytes_out=%u exceeds out_shm=%llu\n",
                (unsigned)drsp.bytes_written, (unsigned long long)out_size);
        goto cleanup;
    }

    dec_w = drsp.width ? drsp.width : orsp.out_width;
    dec_h = drsp.height ? drsp.height : orsp.out_height;
    stride_y = drsp.stride_y ? drsp.stride_y : orsp.out_stride_y;
    stride_uv = drsp.stride_uv ? drsp.stride_uv : orsp.out_stride_uv;
    out_ptr = (const uint8_t *)(uintptr_t)out_addr;

    compute_y_plane_stats(out_ptr, (size_t)drsp.bytes_written,
                          dec_w, dec_h, stride_y,
                          &nz, &y_min, &y_avg, &y_max, &y_crc32);

    printf("PASS: decode sid=%u codec=%s pixfmt=%s %ux%u stride=%u/%u "
           "bytes_in=%zu bytes_out=%u decode_us=%u nz=%u y=%u/%u/%u "
           "y_crc32=0x%08x hw_crc32=0x%08x\n",
           (unsigned)session_id,
           codec_name(codec),
           pixfmt_name(pixfmt),
           (unsigned)dec_w, (unsigned)dec_h,
           (unsigned)stride_y, (unsigned)stride_uv,
           in_len,
           (unsigned)drsp.bytes_written,
           (unsigned)drsp.elapsed_us,
           (unsigned)nz,
           (unsigned)y_min, (unsigned)y_avg, (unsigned)y_max,
           (unsigned)y_crc32,
           (unsigned)drsp.luma_crc32);

    if (out_path) {
        if (write_output_file(out_path, out_ptr, (size_t)drsp.bytes_written) != 0)
            goto cleanup;
        printf("PASS: wrote %u bytes -> %s\n",
               (unsigned)drsp.bytes_written, out_path);
    }

    rc = 0;

cleanup:
    if (out_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, GVU_MEM_TYPE_OUTPUT, mach_task_self(), out_addr);
    if (in_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, GVU_MEM_TYPE_INPUT, mach_task_self(), in_addr);
    if (session_id != 0u) {
        struct gvu_session_close_req creq;
        struct gvu_session_close_rsp crsp;
        size_t close_len = sizeof(crsp);
        memset(&creq, 0, sizeof(creq));
        memset(&crsp, 0, sizeof(crsp));
        creq.session_id = session_id;
        creq.flags = 0u;
        kr = IOConnectCallStructMethod(conn, GVU_SEL_SESSION_CLOSE,
                                       &creq, sizeof(creq), &crsp, &close_len);
        if (kr != KERN_SUCCESS || close_len != sizeof(crsp) || crsp.status != GVU_OK) {
            fprintf(stderr, "FAIL: SESSION_CLOSE kr=0x%x status=%d\n",
                    (unsigned)kr, (int)crsp.status);
            rc = 1;
        }
    }
    free(in_buf);
    return rc;
}

int main(int argc, char **argv)
{
    enum { CMD_INFO = 0, CMD_STATS = 1, CMD_OPEN = 2, CMD_DECODE = 3 } cmd = CMD_INFO;
    uint32_t codec = GVU_CODEC_H264;
    uint32_t pixfmt = GVU_PIXFMT_NV12;
    uint32_t w = 320u, h = 240u;
    const char *in_path = NULL;
    const char *out_path = NULL;
    io_service_t svc = IO_OBJECT_NULL;
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr;
    int rc;

    if (argc >= 2) {
        if (strcmp(argv[1], "info") == 0 && argc == 2) {
            cmd = CMD_INFO;
        } else if (strcmp(argv[1], "stats") == 0 && argc == 2) {
            cmd = CMD_STATS;
        } else if (strcmp(argv[1], "open") == 0) {
            int i = 2;
            cmd = CMD_OPEN;
            while (i < argc) {
                if ((strcmp(argv[i], "--codec") == 0 || strcmp(argv[i], "-c") == 0) &&
                    i + 1 < argc) {
                    if (parse_codec(argv[++i], &codec) != 0) {
                        usage(stderr, argv[0]);
                        return 2;
                    }
                    i++;
                } else if ((strcmp(argv[i], "--pixfmt") == 0 || strcmp(argv[i], "-p") == 0) &&
                           i + 1 < argc) {
                    if (parse_pixfmt(argv[++i], &pixfmt) != 0) {
                        usage(stderr, argv[0]);
                        return 2;
                    }
                    i++;
                } else if (parse_codec(argv[i], &codec) == 0) {
                    i++;
                } else if (parse_pixfmt(argv[i], &pixfmt) == 0) {
                    i++;
                } else {
                    break;
                }
            }
            if (i == argc - 2) {
                if (parse_u32(argv[i], &w) != 0 || parse_u32(argv[i + 1], &h) != 0) {
                    usage(stderr, argv[0]);
                    return 2;
                }
            } else if (i != argc) {
                usage(stderr, argv[0]);
                return 2;
            }
        } else if (strcmp(argv[1], "open-hevc") == 0 && (argc == 2 || argc == 4)) {
            cmd = CMD_OPEN;
            codec = GVU_CODEC_HEVC;
            pixfmt = GVU_PIXFMT_NV12;
            if (argc == 4 && (parse_u32(argv[2], &w) != 0 || parse_u32(argv[3], &h) != 0)) {
                usage(stderr, argv[0]);
                return 2;
            }
        } else if (strcmp(argv[1], "open-p010") == 0 && (argc == 2 || argc == 4)) {
            cmd = CMD_OPEN;
            codec = GVU_CODEC_HEVC;
            pixfmt = GVU_PIXFMT_P010;
            if (argc == 4 && (parse_u32(argv[2], &w) != 0 || parse_u32(argv[3], &h) != 0)) {
                usage(stderr, argv[0]);
                return 2;
            }
        } else if (strcmp(argv[1], "decode") == 0 && argc >= 4 && argc <= 7) {
            cmd = CMD_DECODE;
            if (parse_codec(argv[2], &codec) != 0) {
                usage(stderr, argv[0]);
                return 2;
            }
            in_path = argv[3];
            if (argc == 5) {
                out_path = argv[4];
            } else if (argc == 6) {
                if (parse_u32(argv[4], &w) != 0 || parse_u32(argv[5], &h) != 0) {
                    usage(stderr, argv[0]);
                    return 2;
                }
            } else if (argc == 7) {
                out_path = argv[4];
                if (parse_u32(argv[5], &w) != 0 || parse_u32(argv[6], &h) != 0) {
                    usage(stderr, argv[0]);
                    return 2;
                }
            }
        } else if ((strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0 ||
                    strcmp(argv[1], "help") == 0) && argc == 2) {
            usage(stdout, argv[0]);
            return 0;
        } else {
            usage(stderr, argv[0]);
            return 2;
        }
    }

    svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("GiuliaVPU"));
    if (svc == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: GiuliaVPU service not found\n");
        return 1;
    }
    kr = IOServiceOpen(svc, mach_task_self(), 0u, &conn);
    (void)IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || conn == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: IOServiceOpen(GiuliaVPU) kr=0x%x\n", (unsigned)kr);
        return 1;
    }

    if (cmd == CMD_STATS)
        rc = cmd_stats(conn);
    else if (cmd == CMD_OPEN)
        rc = cmd_open_close(conn, codec, pixfmt, w, h);
    else if (cmd == CMD_DECODE)
        rc = cmd_decode(conn, codec, pixfmt, in_path, out_path, w, h);
    else
        rc = cmd_info(conn);

    (void)IOServiceClose(conn);
    return rc;
}
