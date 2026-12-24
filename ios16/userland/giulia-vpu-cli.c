/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 userspace CLI for GiuliaVPU / GiuliaVPUUserClient
 * (SM8650 Iris VPU v3.3 H.264/HEVC hardware video decoder).
 *
 * Subcommands:
 *   (none) | info  : query GVU_SEL_GET_CAPS and print hardware/firmware capabilities
 *   stats          : query GVU_SEL_GET_STATS (decoded frames, bytes, timing, errors)
 *   open [w h]     : open & cleanly close a test H.264 NV12 session (default 320x240)
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-vpu-cli.sh /path/to/new-output-dir
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "giulia_vpu_uabi.h"

static void usage(FILE *out, const char *argv0)
{
    const char *prog = (argv0 && argv0[0] != '\0') ? argv0 : "giulia-vpu-cli";
    fprintf(out,
            "usage: %s [info|stats|open [width height]]\n"
            "  info                query Iris VPU v3.3 capabilities & firmware version\n"
            "  stats               query cumulative hardware decode counters\n"
            "  open [w h]          open & close a test H.264 NV12 session (default 320x240)\n",
            prog);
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

static int cmd_open_close(io_connect_t conn, uint32_t width, uint32_t height)
{
    struct gvu_session_open_req oreq;
    struct gvu_session_open_rsp orsp;
    struct gvu_session_close_req creq;
    struct gvu_session_close_rsp crsp;
    size_t out_len;
    kern_return_t kr;

    memset(&oreq, 0, sizeof(oreq));
    memset(&orsp, 0, sizeof(orsp));
    oreq.codec = GVU_CODEC_H264;
    oreq.pixfmt = GVU_PIXFMT_NV12;
    oreq.width = width;
    oreq.height = height;
    if (gvu_validate_open_req(&oreq) != GVU_OK) {
        fprintf(stderr, "FAIL: invalid dimensions %ux%u\n", (unsigned)width, (unsigned)height);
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

int main(int argc, char **argv)
{
    enum { CMD_INFO = 0, CMD_STATS = 1, CMD_OPEN = 2 } cmd = CMD_INFO;
    uint32_t w = 320u, h = 240u;
    io_service_t svc = IO_OBJECT_NULL;
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr;
    int rc;

    if (argc >= 2) {
        if (strcmp(argv[1], "info") == 0 && argc == 2) {
            cmd = CMD_INFO;
        } else if (strcmp(argv[1], "stats") == 0 && argc == 2) {
            cmd = CMD_STATS;
        } else if (strcmp(argv[1], "open") == 0 && (argc == 2 || argc == 4)) {
            cmd = CMD_OPEN;
            if (argc == 4) {
                w = (uint32_t)strtoul(argv[2], NULL, 10);
                h = (uint32_t)strtoul(argv[3], NULL, 10);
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
        rc = cmd_open_close(conn, w, h);
    else
        rc = cmd_info(conn);

    (void)IOServiceClose(conn);
    return rc;
}
