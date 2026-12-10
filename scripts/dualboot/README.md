# Lossless Android + iOS 16 Dual-Boot Tooling — OnePlus Ace 5 (`giulia` / `PKG110`)

This directory contains the safety-hardened host and on-device tools for running **untouched stock ColorOS 16 (Slot A + `sda15 userdata`)** alongside **UniXNU iOS 16 (Slot B `boot_b` + `sda16 ios_root`)** with PC-free two-way switching.

## Hardware Safety Redlines (Non-Negotiable)

- **NEVER** write to **LUN 5 (`/dev/block/sdf`)** (modem/EFS: `modemst1`, `modemst2`, `fsg`, `fsc`).
- **NEVER** write to `xbl_{a,b}`, `xbl_config_{a,b}`, `tz_{a,b}`, `hyp_{a,b}`, `abl_{a,b}`, `uefi_{a,b}`, `persist`, or `super` (`sda14`).
- **NEVER** modify **Slot A (`_a`)** Android boot partitions (`boot_a`, `init_boot_a`, `vendor_boot_a`, `dtbo_a`, `vbmeta_a`, `recovery_a`).
- iOS 16 lives strictly in **LUN 4 `boot_b` (`/dev/block/sde48`, 192 MiB)** and **LUN 0 `sda16` (`ios_root`, 32.000 GiB)**.

## Partition Geometry (`LUN 0 /dev/block/sda`)

| Partition | Name | First 4K LBA | Last 4K LBA | 4K Blocks | Size | Role |
|---|---|---:|---:|---:|---:|---|
| `sda1..14` | *(stock untouched)* | `6` | `3,920,349` | `3,920,344` | `14.955 GiB` | 100% bit-for-bit unchanged |
| `sda15` | `userdata` | `3,920,350` | `52,931,583` | `49,011,234` | `186.963 GiB` | Stock ColorOS 16 `/data` (F2FS + FBE + `metadata_encryption`) |
| `sda16` | `ios_root` | `52,931,584` | `61,320,191` | `8,388,608` | `32.000 GiB` | 4 MiB-aligned iOS 16 storage (`[0..16 GiB)` RW HFSX; `[16..32 GiB)` write-locked guard band) |

- `sda16` Type GUID: `0FC63DAF-8483-4772-8E79-3D69D8477DE4`
- `sda16` Deterministic Unique Partition GUID: `A5161050-6975-6C69-6100-556E69584E55`

## Operator Workflow

### 1. Read-Only Slot B Preflight & SHA-256 Golden Backup
Run from a host PC connected to rooted ColorOS 16 (Slot A):
```bash
python3 scripts/dualboot/preflight_and_backup_ace5.py \
  --mode adb \
  --backup-dir ./ace5-golden-backup
```
**GATE:** Every Slot B check (`xbl_b`, `abl_b`, `tz_b`, `hyp_b` ELF; `uefi_b` non-zero; `vendor_boot_b` `VNDRBOOT`; `vbmeta_b` `AVB0`; `dtbo_b` `0xd7b7ab1e`; `boot_a` `SUCCESSFUL=1 && UNBOOTABLE=0`) MUST pass before proceeding.

### 2. Repartition `sda` (With `userdata` Unmounted in Recovery) & Capture `<POST_REPART_CRC32>`
First simulate with `--dry-run`:
```bash
python3 scripts/dualboot/repartition_sda_ace5.py --device /dev/block/sda --dry-run
```
Then apply and save stock + dual-boot GPT backups:
```bash
python3 scripts/dualboot/repartition_sda_ace5.py \
  --device /dev/block/sda \
  --backup-dir /tmp/sda-gpt-backup \
  --verify-sgdisk
```
Record `post_repart_lba0_1_crc32` (`<POST_REPART_CRC32>`) from the output, copy the backup directory off the phone to your PC, then format `userdata` & erase `metadata` once in fastboot so ColorOS 16 initializes cleanly on the 186.963 GiB `sda15`:
```bash
fastboot format:f2fs userdata
fastboot erase metadata
fastboot reboot
```

### 3. Build Dual-Boot iOS 16 Kernel & AVB-Footered `boot_b` Image
1. Bind the XNU UFS driver to `sda16` (`ios_root`) using `scripts/ios16_dualboot_ufs.py` (`apply_dualboot_ios_root_binding(v, block, probe, "<POST_REPART_CRC32>")`) and build `kernel.macho`.
2. Build UEFI with the unaligned initrd scan patch in `GiuliaInitrdDxe.c` (handles stock `vendor_boot_b`'s `18,059,217`-byte unaligned `vendor_ramdisk_size`).
3. Pack a v3 `boot_b` image with an AVB v1.0 `SHA256_RSA4096` hash footer (`AVB0` + `AVBf` at `201,326,592 - 64`) in Android Sparse format so unlocked ABL returns `ERROR_PUBLIC_KEY_REJECTED (5)` (allowed) rather than `ERROR_INVALID_METADATA (6)` (fatal) while leaving `vbmeta_b` 100% untouched:
   ```bash
   python3 scripts/pack-payload.py \
     --firmware Mu-giulia-0.img \
     --firmware-report image-verification.json \
     --payload giulia-esp.fat32 \
     --payload-report giulia-esp.json \
     --header-version 3 \
     --avb-partition-bytes 201326592 \
     --avb-partition-name boot \
     --sparse \
     --output giulia-ios16-boot_b.sparse.img
   ```

### 4. Stage 1 (`fastboot boot`) -> Stage 2 (`boot_b` Flash & 1-Tap Switching)
1. Flash the 16 GiB HFSX rootfs to `ios_root` (`sda16`):
   ```bash
   fastboot flash ios_root giulia-ios16-userdata-ready.sparse.img
   ```
2. Verify first via temporary `fastboot boot` (zero flash to `boot_b`), confirming XNU mounts `ios_root` (`52931584`, `8388608`) and ColorOS 16 on `sda15` remains untouched after reboot.
3. Flash ONLY `boot_b`:
   ```bash
   fastboot flash boot_b giulia-ios16-boot_b.sparse.img
   ```
4. Copy `scripts/dualboot/slot_retry_ace5` (zero-dependency static ARM64 binary built from `slot_retry_ace5.c`, so **no Termux/Python is required on the phone**), `scripts/dualboot/slot_retry_ace5.py`, and `scripts/dualboot/switch_to_ios_ace5.sh` to `/data/adb/dualboot/` on rooted ColorOS 16, and optionally install the 1-tap KernelSU/YuSU module (`scripts/dualboot/ksu-module/{module.prop, action.sh}`) to `/data/adb/modules/ace5_ios16_dualboot/`:
   - **Android -> iOS 16 (PC-free, 1 tap)**: open KernelSU / YuSU Manager → Modules → tap **▶ Action** on **Ace 5 iOS 16 Dual-Boot Switcher** (or run `su -c "sh /data/adb/dualboot/switch_to_ios_ace5.sh"`). This arms `boot_b` with `tries=1` and reboots straight into standalone 8-core iOS 16.
   - **iOS 16 -> Android (PC-free)**: reboot or power-cycle the phone; `abl_b` sees `boot_b` `tries == 0 && !successful` and automatically returns to ColorOS 16 on Slot A!

## Rollback Instructions

### Level 1 — Immediate Return to ColorOS 16 (Zero Flashing)
- Under `tries=1`: simply reboot or hold Power ~10 s; ABL automatically falls back to Slot A.
- From fastboot (`Vol- + Power`):
  ```bash
  fastboot --set-active=a
  fastboot reboot
  ```

### Level 2 — Restore Stock `boot_b` (Keep `sda16` Unused)
```bash
fastboot flash boot_b ./ace5-golden-backup/boot_b.img
fastboot --set-active=a
fastboot reboot
```

### Level 3 — Restore Factory Single-Boot `sda` GPT (Reclaim 32 GiB `sda16`)
Boot recovery (with `userdata` unmounted) and run:
```bash
python3 scripts/dualboot/repartition_sda_ace5.py \
  --device /dev/block/sda \
  --rollback \
  --backup-dir /path/to/sda-gpt-backup \
  --verify-sgdisk
```
Then in fastboot: `fastboot format:f2fs userdata && fastboot erase metadata && fastboot reboot`.

## ColorOS OTA Warning
Android A/B OTAs write to the inactive slot (Slot B), overwriting `boot_b` (while leaving `sda16 ios_root` intact). Disable automatic system updates in Developer Options; if you intentionally take an OTA, let it complete and re-flash `boot_b` once back on Slot A.
