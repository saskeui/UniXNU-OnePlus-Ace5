/*
 * Hardened zero-dependency LUN-4 (sde) single-trial boot_b tries=1 helper
 * for OnePlus Ace 5 (giulia / PKG110).
 *
 * Companion to slot_retry_ace5.py so PC-free 1-tap switching from ColorOS 16
 * (Slot A) to iOS 16 (Slot B, tries=1) works natively via KernelSU without
 * requiring Termux or Python on the phone.
 *
 * Enforces the exact same safety invariants as slot_retry_ace5.py:
 *   - Strictly allows only /dev/block/sde for live block devices; explicitly
 *     blocks /dev/block/sdf (LUN 5 baseband/EFS) and all other LUNs.
 *   - Verifies Primary & Backup 4096-byte GPT headers, entry arrays, CRC32s,
 *     cross-links, disk GUIDs, and identical Primary/Backup tables.
 *   - Asserts boot_a has SUCCESSFUL=1 and UNBOOTABLE=0 before any edit.
 *   - Asserts boot_b has ACTIVE=1, SUCCESSFUL=0, UNBOOTABLE=0, tries >= 1.
 *   - Modifies ONLY boot_b attribute bits [53:51] and header CRCs, verifies
 *     byte-level diffs, writes Backup then Primary, fsyncs, and verifies
 *     exact readback.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SECTOR_SIZE 4096U
#define GPT_ENTRY_SIZE 128U
#define GPT_REVISION 0x00010000U
#define BOOT_B_PART_BYTES 201326592ULL

#define ATTR_ACTIVE (1ULL << 50)
#define ATTR_TRIES_SHIFT 51U
#define ATTR_TRIES_MASK (7ULL << ATTR_TRIES_SHIFT)
#define ATTR_SUCCESSFUL (1ULL << 54)
#define ATTR_UNBOOTABLE (1ULL << 55)

static uint32_t crc32_ieee(const uint8_t *buf, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void wr64(uint8_t *p, uint64_t v) {
    wr32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr32(p + 4, (uint32_t)(v >> 32));
}

static bool pread_exact(int fd, off_t off, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = pread(fd, buf + got, len - got, off + (off_t)got);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += (size_t)n;
    }
    return true;
}

static bool pwrite_exact(int fd, off_t off, const uint8_t *buf, size_t len) {
    size_t put = 0;
    while (put < len) {
        ssize_t n = pwrite(fd, buf + put, len - put, off + (off_t)put);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        put += (size_t)n;
    }
    return true;
}

static bool contains_ci(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i];
            char b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool validate_device_path(const char *path, bool allow_image_file, char *resolved_out, size_t out_sz) {
    char realbuf[PATH_MAX];
    if (!realpath(path, realbuf)) {
        fprintf(stderr, "ERROR: Target path does not exist or cannot be resolved: %s (%s)\n", path, strerror(errno));
        return false;
    }
    if (contains_ci(path, "sdf") || contains_ci(realbuf, "sdf")) {
        fprintf(stderr, "SAFETY REFUSAL: LUN 5 baseband/EFS device (%s -> %s) is permanently forbidden!\n", path, realbuf);
        return false;
    }
    struct stat st;
    if (stat(realbuf, &st) != 0) {
        fprintf(stderr, "ERROR: stat(%s) failed: %s\n", realbuf, strerror(errno));
        return false;
    }
    if (S_ISBLK(st.st_mode)) {
        if (strcmp(realbuf, "/dev/block/sde") != 0) {
            fprintf(stderr, "SAFETY REFUSAL: Live block device must resolve strictly to /dev/block/sde, got %s -> %s\n",
                    path, realbuf);
            return false;
        }
    } else if (allow_image_file && S_ISREG(st.st_mode)) {
        const char *bn1 = base_name(path);
        const char *bn2 = base_name(realbuf);
        const char *forb[] = {"sdf", "sdb", "sdc", "sdd", "sda"};
        for (size_t i = 0; i < sizeof(forb) / sizeof(forb[0]); i++) {
            if (strcasecmp(bn1, forb[i]) == 0 || strcasecmp(bn2, forb[i]) == 0) {
                fprintf(stderr, "SAFETY REFUSAL: Refusing target matching forbidden LUN name %s: %s\n", forb[i], path);
                return false;
            }
        }
    } else {
        fprintf(stderr, "SAFETY REFUSAL: Refusing non-/dev/block/sde path %s -> %s\n", path, realbuf);
        return false;
    }
    if (strlen(realbuf) + 1 > out_sz) return false;
    strcpy(resolved_out, realbuf);
    return true;
}

typedef struct {
    uint32_t hdr_size;
    uint32_t hdr_crc;
    uint64_t current_lba;
    uint64_t backup_lba;
    uint64_t first_usable;
    uint64_t last_usable;
    uint8_t disk_guid[16];
    uint64_t entries_lba;
    uint32_t num_entries;
    uint32_t entry_size;
    uint32_t entries_crc;
    size_t entries_bytes;
} gpt_hdr_t;

static uint32_t gpt_hdr_crc(const uint8_t *sector, uint32_t hdr_size) {
    uint8_t tmp[SECTOR_SIZE];
    memcpy(tmp, sector, hdr_size);
    memset(tmp + 16, 0, 4);
    return crc32_ieee(tmp, hdr_size);
}

static bool parse_gpt_hdr(const uint8_t *sector, const char *label, gpt_hdr_t *out) {
    if (memcmp(sector, "EFI PART", 8) != 0) {
        fprintf(stderr, "ERROR: %s: invalid GPT signature\n", label);
        return false;
    }
    uint32_t rev = rd32(sector + 8);
    uint32_t hdr_size = rd32(sector + 12);
    uint32_t hdr_crc = rd32(sector + 16);
    uint32_t reserved = rd32(sector + 20);
    if (rev != GPT_REVISION || hdr_size < 92 || hdr_size > SECTOR_SIZE || reserved != 0) {
        fprintf(stderr, "ERROR: %s: invalid GPT version/size/reserved\n", label);
        return false;
    }
    uint32_t calc = gpt_hdr_crc(sector, hdr_size);
    if (calc != hdr_crc) {
        fprintf(stderr, "ERROR: %s: header CRC mismatch (stored=0x%08x calc=0x%08x)\n", label, hdr_crc, calc);
        return false;
    }
    out->hdr_size = hdr_size;
    out->hdr_crc = hdr_crc;
    out->current_lba = rd64(sector + 24);
    out->backup_lba = rd64(sector + 32);
    out->first_usable = rd64(sector + 40);
    out->last_usable = rd64(sector + 48);
    memcpy(out->disk_guid, sector + 56, 16);
    out->entries_lba = rd64(sector + 72);
    out->num_entries = rd32(sector + 80);
    out->entry_size = rd32(sector + 84);
    out->entries_crc = rd32(sector + 88);
    if (out->entry_size != GPT_ENTRY_SIZE || out->num_entries == 0 || out->num_entries > 1024) {
        fprintf(stderr, "ERROR: %s: unsupported GPT entry geometry\n", label);
        return false;
    }
    out->entries_bytes = (size_t)out->num_entries * GPT_ENTRY_SIZE;
    return true;
}

static bool entry_is_empty(const uint8_t *ent) {
    for (int i = 0; i < 16; i++) {
        if (ent[i] != 0) return false;
    }
    return true;
}

static bool entry_name_equals(const uint8_t *ent, const char *ascii) {
    size_t len = strlen(ascii);
    if (len > 36) return false;
    for (size_t i = 0; i < 36; i++) {
        uint16_t ch = (uint16_t)ent[56 + i * 2] | ((uint16_t)ent[56 + i * 2 + 1] << 8);
        if (i < len) {
            if (ch != (uint16_t)(unsigned char)ascii[i]) return false;
        } else {
            return ch == 0;
        }
    }
    return true;
}

static int find_unique_entry(const uint8_t *entries, uint32_t num_entries, const char *name) {
    int found = -1;
    for (uint32_t i = 0; i < num_entries; i++) {
        const uint8_t *e = entries + (size_t)i * GPT_ENTRY_SIZE;
        if (entry_is_empty(e)) continue;
        if (entry_name_equals(e, name)) {
            if (found >= 0) {
                fprintf(stderr, "ERROR: duplicate GPT entry %s\n", name);
                return -1;
            }
            found = (int)i;
        }
    }
    if (found < 0) {
        fprintf(stderr, "ERROR: missing GPT entry %s\n", name);
    }
    return found;
}

static void rebuild_hdr(uint8_t *dst, const uint8_t *orig, uint32_t hdr_size, uint32_t new_entries_crc) {
    memcpy(dst, orig, SECTOR_SIZE);
    wr32(dst + 88, new_entries_crc);
    wr32(dst + 16, 0);
    wr32(dst + 16, gpt_hdr_crc(dst, hdr_size));
}

static int verify_boot_b_image(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "ERROR: Cannot open boot_b %s: %s\n", path, strerror(errno));
        return 1;
    }
    uint8_t hdr[SECTOR_SIZE];
    if (!pread_exact(fd, 0, hdr, sizeof(hdr))) {
        fprintf(stderr, "ERROR: Short read on boot_b header\n");
        close(fd);
        return 1;
    }
    if (memcmp(hdr, "ANDROID!", 8) != 0) {
        fprintf(stderr, "ERROR: %s missing ANDROID! magic\n", path);
        close(fd);
        return 1;
    }
    uint32_t hver = rd32(hdr + 40);
    if (hver != 3U) {
        fprintf(stderr, "ERROR: %s has boot header_version=%u (expected 3)\n", path, hver);
        close(fd);
        return 1;
    }
    uint8_t footer[64];
    if (!pread_exact(fd, (off_t)(BOOT_B_PART_BYTES - 64ULL), footer, sizeof(footer))) {
        fprintf(stderr, "ERROR: Short read on boot_b AVBf footer at 192 MiB - 64\n");
        close(fd);
        return 1;
    }
    close(fd);
    if (memcmp(footer, "AVBf", 4) != 0) {
        fprintf(stderr, "ERROR: %s missing AVBf footer at 192 MiB - 64 (would fail unlocked ABL AVB!)\n", path);
        return 1;
    }
    printf("OK: boot_b verified (ANDROID! v3 + AVBf footer present)\n");
    return 0;
}

static void print_slot_json(uint64_t attr) {
    printf("{\"raw_hex\":\"0x%016" PRIx64 "\",\"active\":%s,\"tries\":%u,\"successful\":%s,\"unbootable\":%s}",
           attr,
           (attr & ATTR_ACTIVE) ? "true" : "false",
           (unsigned)((attr & ATTR_TRIES_MASK) >> ATTR_TRIES_SHIFT),
           (attr & ATTR_SUCCESSFUL) ? "true" : "false",
           (attr & ATTR_UNBOOTABLE) ? "true" : "false");
}

int main(int argc, char **argv) {
    const char *device = "/dev/block/sde";
    const char *verify_boot_b_path = NULL;
    int tries = 1;
    bool dry_run = false;
    bool inspect_only = false;
    bool allow_image_file = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) {
            device = argv[++i];
        } else if (strcmp(argv[i], "--tries") == 0 && i + 1 < argc) {
            tries = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = true;
        } else if (strcmp(argv[i], "--inspect") == 0) {
            inspect_only = true;
        } else if (strcmp(argv[i], "--allow-image-file") == 0) {
            allow_image_file = true;
        } else if (strcmp(argv[i], "--verify-boot-b") == 0 && i + 1 < argc) {
            verify_boot_b_path = argv[++i];
        } else {
            fprintf(stderr, "Usage: %s [--device /dev/block/sde] [--tries 1] [--dry-run] [--inspect] [--allow-image-file] [--verify-boot-b /dev/block/sde48]\n", argv[0]);
            return 2;
        }
    }

    if (verify_boot_b_path) {
        return verify_boot_b_image(verify_boot_b_path);
    }

    if (!inspect_only && (tries < 1 || tries > 3)) {
        fprintf(stderr, "ERROR: tries must be in 1..3, got %d\n", tries);
        return 1;
    }

    char resolved[PATH_MAX];
    if (!validate_device_path(device, allow_image_file, resolved, sizeof(resolved))) {
        return 1;
    }

    int fd = open(resolved, (dry_run || inspect_only) ? O_RDONLY : O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "ERROR: open(%s) failed: %s\n", resolved, strerror(errno));
        return 1;
    }

    uint8_t pri_hdr_sec[SECTOR_SIZE], bak_hdr_sec[SECTOR_SIZE];
    gpt_hdr_t pri, bak;
    uint8_t *pri_raw = NULL, *bak_raw = NULL, *new_pri_raw = NULL, *new_bak_raw = NULL, *rb_buf = NULL;
    int rc = 1;

    if (!pread_exact(fd, (off_t)SECTOR_SIZE, pri_hdr_sec, SECTOR_SIZE)) {
        fprintf(stderr, "ERROR: failed reading primary GPT header\n");
        goto out;
    }
    if (!parse_gpt_hdr(pri_hdr_sec, "primary GPT", &pri)) goto out;
    if (pri.current_lba != 1ULL) {
        fprintf(stderr, "ERROR: primary current_lba != 1\n");
        goto out;
    }

    size_t ent_sectors = (pri.entries_bytes + SECTOR_SIZE - 1U) / SECTOR_SIZE;
    size_t ent_raw_bytes = ent_sectors * SECTOR_SIZE;
    pri_raw = malloc(ent_raw_bytes);
    bak_raw = malloc(ent_raw_bytes);
    if (!pri_raw || !bak_raw) goto out;

    if (!pread_exact(fd, (off_t)(pri.entries_lba * SECTOR_SIZE), pri_raw, ent_raw_bytes)) {
        fprintf(stderr, "ERROR: failed reading primary GPT entries\n");
        goto out;
    }
    if (crc32_ieee(pri_raw, pri.entries_bytes) != pri.entries_crc) {
        fprintf(stderr, "ERROR: primary GPT entry array CRC32 mismatch\n");
        goto out;
    }

    if (!pread_exact(fd, (off_t)(pri.backup_lba * SECTOR_SIZE), bak_hdr_sec, SECTOR_SIZE)) {
        fprintf(stderr, "ERROR: failed reading backup GPT header\n");
        goto out;
    }
    if (!parse_gpt_hdr(bak_hdr_sec, "backup GPT", &bak)) goto out;
    if (bak.current_lba != pri.backup_lba || bak.backup_lba != 1ULL ||
        bak.num_entries != pri.num_entries || bak.entry_size != pri.entry_size ||
        memcmp(bak.disk_guid, pri.disk_guid, 16) != 0) {
        fprintf(stderr, "ERROR: Primary and Backup GPT headers do not match\n");
        goto out;
    }

    if (!pread_exact(fd, (off_t)(bak.entries_lba * SECTOR_SIZE), bak_raw, ent_raw_bytes)) {
        fprintf(stderr, "ERROR: failed reading backup GPT entries\n");
        goto out;
    }
    if (crc32_ieee(bak_raw, bak.entries_bytes) != bak.entries_crc) {
        fprintf(stderr, "ERROR: backup GPT entry array CRC32 mismatch\n");
        goto out;
    }
    if (memcmp(pri_raw, bak_raw, pri.entries_bytes) != 0) {
        fprintf(stderr, "ERROR: Primary and Backup GPT entry arrays differ; refusing edit\n");
        goto out;
    }

    int idx_a = find_unique_entry(pri_raw, pri.num_entries, "boot_a");
    int idx_b = find_unique_entry(pri_raw, pri.num_entries, "boot_b");
    if (idx_a < 0 || idx_b < 0) goto out;

    uint64_t attr_a = rd64(pri_raw + (size_t)idx_a * GPT_ENTRY_SIZE + 48);
    uint64_t attr_b = rd64(pri_raw + (size_t)idx_b * GPT_ENTRY_SIZE + 48);
    bool boot_a_safe = ((attr_a & ATTR_SUCCESSFUL) != 0) && ((attr_a & ATTR_UNBOOTABLE) == 0);

    if (inspect_only) {
        printf("{\"device\":\"%s\",\"boot_a_index\":%d,\"boot_b_index\":%d,\"boot_a\":", resolved, idx_a + 1, idx_b + 1);
        print_slot_json(attr_a);
        printf(",\"boot_b_before\":");
        print_slot_json(attr_b);
        printf(",\"boot_a_fallback_safe\":%s,\"modified\":false}\n", boot_a_safe ? "true" : "false");
        rc = 0;
        goto out;
    }

    if (!boot_a_safe) {
        fprintf(stderr, "SAFETY REFUSAL: boot_a is NOT a safe fallback slot (attr=0x%016" PRIx64 ")\n", attr_a);
        goto out;
    }
    if ((attr_b & ATTR_ACTIVE) == 0) {
        fprintf(stderr, "SAFETY REFUSAL: boot_b is NOT ACTIVE (attr=0x%016" PRIx64 "). Call setActiveBootSlot(1) first!\n", attr_b);
        goto out;
    }
    if ((attr_b & ATTR_SUCCESSFUL) != 0 || (attr_b & ATTR_UNBOOTABLE) != 0) {
        fprintf(stderr, "SAFETY REFUSAL: boot_b has unexpected SUCCESSFUL/UNBOOTABLE flags (attr=0x%016" PRIx64 ")\n", attr_b);
        goto out;
    }
    unsigned cur_tries = (unsigned)((attr_b & ATTR_TRIES_MASK) >> ATTR_TRIES_SHIFT);
    if (cur_tries < 1U) {
        fprintf(stderr, "SAFETY REFUSAL: boot_b tries_remaining is already 0 (attr=0x%016" PRIx64 ")\n", attr_b);
        goto out;
    }

    uint64_t new_attr_b = (attr_b & ~ATTR_TRIES_MASK) | (((uint64_t)tries & 7ULL) << ATTR_TRIES_SHIFT);
    new_pri_raw = malloc(ent_raw_bytes);
    new_bak_raw = malloc(ent_raw_bytes);
    if (!new_pri_raw || !new_bak_raw) goto out;
    memcpy(new_pri_raw, pri_raw, ent_raw_bytes);
    memcpy(new_bak_raw, bak_raw, ent_raw_bytes);

    size_t b_attr_off = (size_t)idx_b * GPT_ENTRY_SIZE + 48U;
    wr64(new_pri_raw + b_attr_off, new_attr_b);
    wr64(new_bak_raw + b_attr_off, new_attr_b);

    uint32_t new_ent_crc = crc32_ieee(new_pri_raw, pri.entries_bytes);
    uint8_t new_pri_hdr[SECTOR_SIZE], new_bak_hdr[SECTOR_SIZE];
    rebuild_hdr(new_pri_hdr, pri_hdr_sec, pri.hdr_size, new_ent_crc);
    rebuild_hdr(new_bak_hdr, bak_hdr_sec, bak.hdr_size, new_ent_crc);

    /* Strict byte-diff invariant check before ANY write */
    for (size_t i = 0; i < ent_raw_bytes; i++) {
        if (pri_raw[i] != new_pri_raw[i] && !(i >= b_attr_off && i < b_attr_off + 8U)) {
            fprintf(stderr, "INTERNAL SAFETY ABORT: unexpected entry diff at byte %zu\n", i);
            goto out;
        }
        if (bak_raw[i] != new_bak_raw[i] && !(i >= b_attr_off && i < b_attr_off + 8U)) {
            fprintf(stderr, "INTERNAL SAFETY ABORT: unexpected backup entry diff at byte %zu\n", i);
            goto out;
        }
    }
    for (size_t i = 0; i < SECTOR_SIZE; i++) {
        bool allowed = (i >= 16U && i < 20U) || (i >= 88U && i < 92U);
        if ((pri_hdr_sec[i] != new_pri_hdr[i] || bak_hdr_sec[i] != new_bak_hdr[i]) && !allowed) {
            fprintf(stderr, "INTERNAL SAFETY ABORT: unexpected header diff at byte %zu\n", i);
            goto out;
        }
    }

    if (!dry_run) {
        if (!pwrite_exact(fd, (off_t)(bak.entries_lba * SECTOR_SIZE), new_bak_raw, ent_raw_bytes) ||
            !pwrite_exact(fd, (off_t)(pri.backup_lba * SECTOR_SIZE), new_bak_hdr, SECTOR_SIZE) ||
            !pwrite_exact(fd, (off_t)(pri.entries_lba * SECTOR_SIZE), new_pri_raw, ent_raw_bytes) ||
            !pwrite_exact(fd, (off_t)SECTOR_SIZE, new_pri_hdr, SECTOR_SIZE)) {
            fprintf(stderr, "ERROR: pwrite failed during GPT update: %s\n", strerror(errno));
            goto out;
        }
        if (fsync(fd) != 0) {
            fprintf(stderr, "ERROR: fsync failed: %s\n", strerror(errno));
            goto out;
        }
        /* Independent readback verification */
        uint8_t rb_pri_hdr[SECTOR_SIZE], rb_bak_hdr[SECTOR_SIZE];
        rb_buf = malloc(ent_raw_bytes);
        if (!rb_buf) goto out;
        if (!pread_exact(fd, (off_t)SECTOR_SIZE, rb_pri_hdr, SECTOR_SIZE) ||
            memcmp(rb_pri_hdr, new_pri_hdr, SECTOR_SIZE) != 0 ||
            !pread_exact(fd, (off_t)(pri.backup_lba * SECTOR_SIZE), rb_bak_hdr, SECTOR_SIZE) ||
            memcmp(rb_bak_hdr, new_bak_hdr, SECTOR_SIZE) != 0 ||
            !pread_exact(fd, (off_t)(pri.entries_lba * SECTOR_SIZE), rb_buf, ent_raw_bytes) ||
            memcmp(rb_buf, new_pri_raw, ent_raw_bytes) != 0 ||
            !pread_exact(fd, (off_t)(bak.entries_lba * SECTOR_SIZE), rb_buf, ent_raw_bytes) ||
            memcmp(rb_buf, new_bak_raw, ent_raw_bytes) != 0) {
            fprintf(stderr, "ERROR: readback verification failed after GPT write!\n");
            goto out;
        }
    }

    printf("{\"device\":\"%s\",\"boot_a\":", resolved);
    print_slot_json(attr_a);
    printf(",\"boot_b_before\":");
    print_slot_json(attr_b);
    printf(",\"boot_b_after\":");
    print_slot_json(new_attr_b);
    printf(",\"dry_run\":%s,\"modified\":%s}\n", dry_run ? "true" : "false", dry_run ? "false" : "true");
    rc = 0;

out:
    free(rb_buf);
    free(new_bak_raw);
    free(new_pri_raw);
    free(bak_raw);
    free(pri_raw);
    close(fd);
    return rc;
}
