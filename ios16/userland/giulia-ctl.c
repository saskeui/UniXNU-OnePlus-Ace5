/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 system control & telemetry CLI for OnePlus Ace 5
 * (SM8650 giulia / UniXNU iOS 16.7.16).
 *
 * Subcommands:
 *   (none) | status               : print Darwin kernel/CPU/RAM/uptime, active
 *                                   SM8650 EPSS CPU profile, and live Giulia
 *                                   IOKit driver service availability
 *   cpu [eco|balanced|perf|0|1|2] : query or switch hw.giulia_cpu_profile
 *   services                      : probe all Giulia IOKit services
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-ctl.sh /path/to/new-output-dir
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <time.h>

#include <IOKit/IOKitLib.h>

static const char *const k_giulia_services[] = {
    "GiuliaPlatformResources",
    "GiuliaDisplay",
    "GiuliaTouch",
    "GiuliaGPU",
    "GiuliaVPU",
    "GiuliaAudio",
    "GiuliaBluetooth",
    "GiuliaWifi",
};

static const char *profile_name(int v)
{
    switch (v) {
    case 0: return "eco";
    case 1: return "balanced";
    case 2: return "perf";
    default: return "unknown";
    }
}

static int parse_profile(const char *arg, int *out)
{
    if (!arg || !out)
        return -1;
    if (strcmp(arg, "eco") == 0 || strcmp(arg, "0") == 0) {
        *out = 0;
        return 0;
    }
    if (strcmp(arg, "balanced") == 0 || strcmp(arg, "1") == 0) {
        *out = 1;
        return 0;
    }
    if (strcmp(arg, "perf") == 0 || strcmp(arg, "2") == 0) {
        *out = 2;
        return 0;
    }
    return -1;
}

static void usage(FILE *out, const char *argv0)
{
    const char *prog = (argv0 && argv0[0] != '\0') ? argv0 : "giulia-ctl";
    fprintf(out,
            "usage: %s [status|cpu [eco|balanced|perf|0|1|2]|services]\n"
            "  status                print system info, CPU profile, and IOKit service status\n"
            "  cpu [profile]         get or set hw.giulia_cpu_profile (0=eco, 1=balanced, 2=perf)\n"
            "  services              probe live Giulia IOKit service presence\n",
            prog);
}

static int sysctl_read_str(const char *name, char *buf, size_t cap)
{
    size_t len = cap;
    if (cap == 0u)
        return -1;
    buf[0] = '\0';
    if (sysctlbyname(name, buf, &len, NULL, 0) != 0)
        return -1;
    buf[cap - 1u] = '\0';
    return 0;
}

static int sysctl_read_int(const char *name, int *out)
{
    size_t len = sizeof(*out);
    *out = 0;
    return sysctlbyname(name, out, &len, NULL, 0) == 0 ? 0 : -1;
}

static int sysctl_read_u64(const char *name, uint64_t *out)
{
    size_t len = sizeof(*out);
    *out = 0u;
    return sysctlbyname(name, out, &len, NULL, 0) == 0 ? 0 : -1;
}

static int probe_iokit_service(const char *class_name)
{
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault,
                                                   IOServiceMatching(class_name));
    if (svc == IO_OBJECT_NULL)
        return 0;
    (void)IOObjectRelease(svc);
    return 1;
}

static int cmd_services(void)
{
    size_t i;
    size_t n = sizeof(k_giulia_services) / sizeof(k_giulia_services[0]);
    unsigned present = 0u;

    printf("giulia-ctl services:\n");
    for (i = 0u; i < n; ++i) {
        int ok = probe_iokit_service(k_giulia_services[i]);
        if (ok)
            present++;
        printf("  %-24s %s\n", k_giulia_services[i], ok ? "ONLINE" : "absent");
    }
    printf("summary: %u/%zu Giulia IOKit services online\n", present, n);
    return present > 0u ? 0 : 1;
}

static int cmd_cpu(int argc, char **argv)
{
    int cur = -1;
    if (argc == 2) {
        if (sysctl_read_int("hw.giulia_cpu_profile", &cur) != 0) {
            fprintf(stderr, "FAIL: read hw.giulia_cpu_profile errno=%d (%s)\n",
                    errno, strerror(errno));
            return 1;
        }
        printf("hw.giulia_cpu_profile=%d (%s)\n", cur, profile_name(cur));
        return 0;
    }
    if (argc == 3) {
        int want = -1;
        int after = -1;
        if (parse_profile(argv[2], &want) != 0) {
            fprintf(stderr, "FAIL: invalid CPU profile '%s' (expected eco|balanced|perf|0|1|2)\n",
                    argv[2]);
            return 2;
        }
        (void)sysctl_read_int("hw.giulia_cpu_profile", &cur);
        if (sysctlbyname("hw.giulia_cpu_profile", NULL, NULL, &want, sizeof(want)) != 0) {
            fprintf(stderr, "FAIL: write hw.giulia_cpu_profile=%d (%s) errno=%d (%s)\n",
                    want, profile_name(want), errno, strerror(errno));
            return 1;
        }
        if (sysctl_read_int("hw.giulia_cpu_profile", &after) != 0) {
            fprintf(stderr, "FAIL: verify hw.giulia_cpu_profile errno=%d (%s)\n",
                    errno, strerror(errno));
            return 1;
        }
        printf("PASS: hw.giulia_cpu_profile %d (%s) -> %d (%s)\n",
               cur, profile_name(cur), after, profile_name(after));
        return after == want ? 0 : 1;
    }
    usage(stderr, argv[0]);
    return 2;
}

static int cmd_status(void)
{
    char release[64];
    char osvers[64];
    char machine[64];
    int ncpu = 0, activecpu = 0, prof = -1;
    uint64_t memsize = 0u;
    struct timeval boottime;
    size_t bt_len = sizeof(boottime);
    long long uptime_s = -1;

    (void)sysctl_read_str("kern.osrelease", release, sizeof(release));
    (void)sysctl_read_str("kern.osversion", osvers, sizeof(osvers));
    (void)sysctl_read_str("hw.machine", machine, sizeof(machine));
    (void)sysctl_read_int("hw.ncpu", &ncpu);
    (void)sysctl_read_int("hw.activecpu", &activecpu);
    (void)sysctl_read_u64("hw.memsize", &memsize);

    memset(&boottime, 0, sizeof(boottime));
    if (sysctlbyname("kern.boottime", &boottime, &bt_len, NULL, 0) == 0 && boottime.tv_sec > 0) {
        time_t now = time(NULL);
        if (now >= boottime.tv_sec)
            uptime_s = (long long)(now - boottime.tv_sec);
    }

    printf("giulia-ctl status:\n");
    printf("  machine     = %s\n", machine[0] ? machine : "unknown");
    printf("  darwin      = %s (build %s)\n",
           release[0] ? release : "unknown",
           osvers[0] ? osvers : "unknown");
    printf("  cpus        = %d/%d active\n", activecpu, ncpu);
    printf("  memory      = %llu MiB (%llu bytes)\n",
           (unsigned long long)(memsize / (UINT64_C(1024) * UINT64_C(1024))),
           (unsigned long long)memsize);
    if (uptime_s >= 0)
        printf("  uptime      = %lld s\n", uptime_s);
    if (sysctl_read_int("hw.giulia_cpu_profile", &prof) == 0)
        printf("  cpu_profile = %d (%s)\n", prof, profile_name(prof));
    else
        printf("  cpu_profile = unavailable (errno=%d)\n", errno);

    return cmd_services();
}

int main(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "status") == 0))
        return cmd_status();
    if (argc >= 2 && strcmp(argv[1], "cpu") == 0)
        return cmd_cpu(argc, argv);
    if (argc == 2 && strcmp(argv[1], "services") == 0)
        return cmd_services();
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 ||
                      strcmp(argv[1], "--help") == 0 ||
                      strcmp(argv[1], "help") == 0)) {
        usage(stdout, argv[0]);
        return 0;
    }
    fprintf(stderr, "FAIL: unknown or invalid arguments\n");
    usage(stderr, argv[0]);
    return 2;
}
