#!/usr/bin/env python3
"""Safe LUN-0 (sda) lossless dual-boot repartition & rollback tool for OnePlus Ace 5 (giulia / PKG110).

Edits ONLY GPT entries 15 and 16 on LUN 0 (/dev/block/sda, 61,321,216 x 4096 B sectors):
  - sda1..sda14 : 100% bit-for-bit UNCHANGED (ssd, persist, ..., metadata, ..., super)
  - sda15       : userdata  (3,920,350 .. 52,931,583, 49,011,234 sectors = 186.963 GiB)
                  preserves original Type GUID, Unique Partition GUID, attributes & name
  - sda16       : ios_root  (52,931,584 .. 61,320,191, 8,388,608 sectors = exact 32.000 GiB)
                  4 MiB aligned; Type GUID 0FC63DAF-8483-4772-8E79-3D69D8477DE4
                  Fixed Unique GUID A5161050-6975-6C69-6100-556E69584E55

Also computes and prints the exact post-repartition CRC32 of sda LBA 0..1
(8192 bytes) needed by XNU's vermeer_ufs_probe.c (EXPECTED_CRC32), supports
--dry-run offline simulation, optional sgdisk --verify cross-checking, and
exact --rollback restoration from sda_gpt_pri_stock.bin + sda_gpt_bak_stock.bin.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import uuid
import zlib

SECTOR_SIZE = 4096
GPT_SIGNATURE = b"EFI PART"
GPT_REVISION = 0x00010000
GPT_ENTRY_SIZE = 128

# Exact verified OnePlus Ace 5 (PKG110 256 GB) LUN 0 sda geometry
EXPECTED_TOTAL_SECTORS = 61321216
EXPECTED_LAST_LBA = 61321215
EXPECTED_FIRST_USABLE = 6
EXPECTED_LAST_USABLE = 61321210
EXPECTED_NUM_ENTRIES = 32
EXPECTED_ENTRIES_LBA = 2
EXPECTED_SDA14_LAST_LBA = 3920349

STOCK_USERDATA_FIRST_LBA = 3920350
STOCK_USERDATA_LAST_LBA = 61321210

DUALBOOT_USERDATA_FIRST_LBA = 3920350
DUALBOOT_USERDATA_LAST_LBA = 52931583
DUALBOOT_USERDATA_BLOCKS = 49011234

DUALBOOT_IOS_ROOT_NAME = "ios_root"
DUALBOOT_IOS_ROOT_FIRST_LBA = 52931584
DUALBOOT_IOS_ROOT_LAST_LBA = 61320191
DUALBOOT_IOS_ROOT_BLOCKS = 8388608  # exact 32.000 GiB
DUALBOOT_IOS_ROOT_TYPE_GUID = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
DUALBOOT_IOS_ROOT_UNIQUE_GUID = "A5161050-6975-6C69-6100-556E69584E55"

ALLOWED_LIVE_DEVICE = "/dev/block/sda"
EXPECTED_STOCK_PREFIX_NAMES = (
    "ssd",
    "persist",
    "misc",
    "keystore",
    "frp",
    "vbmeta_system_a",
    "vbmeta_system_b",
    "vbmeta_vendor_a",
    "vbmeta_vendor_b",
    "metadata",
    "rawdump",
    "splash_odm",
    "hybridswap",
    "super",
)


class RepartitionError(RuntimeError):
    """Raised when any GPT invariant, alignment, or safety rule fails."""


def _crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _gpt_header_crc(header_sector: bytes) -> int:
    hdr_size = struct.unpack_from("<I", header_sector, 12)[0]
    buf = bytearray(header_sector[:hdr_size])
    buf[16:20] = b"\x00\x00\x00\x00"
    return _crc32(bytes(buf))


def _encode_gpt_name(name: str) -> bytes:
    raw = name.encode("utf-16le")
    if len(raw) > 72:
        raise RepartitionError(f"GPT partition name too long: {name!r}")
    return raw.ljust(72, b"\x00")


def _decode_gpt_name(entry: bytes) -> str:
    return entry[56:128].decode("utf-16le", errors="strict").split("\x00", 1)[0]


def validate_target_path(path_str: str, allow_image_file: bool = False) -> Path:
    raw_name = Path(path_str).name.lower()
    real_str = os.path.realpath(path_str)
    real_name = Path(real_str).name.lower()

    for forbidden in ("sdf", "sde", "sdb", "sdc", "sdd"):
        if raw_name == forbidden or real_name == forbidden or f"/dev/block/{forbidden}" in real_str.lower():
            raise RepartitionError(
                f"SAFETY REFUSAL: Refusing protected LUN {path_str!r} -> {real_str!r} "
                f"(repartitioning is restricted strictly to {ALLOWED_LIVE_DEVICE})"
            )

    p = Path(real_str)
    if not p.exists():
        raise RepartitionError(f"Target path does not exist: {path_str!r}")
    st = p.stat()
    if stat.S_ISBLK(st.st_mode):
        if real_str != ALLOWED_LIVE_DEVICE:
            raise RepartitionError(
                f"SAFETY REFUSAL: Live block device must be {ALLOWED_LIVE_DEVICE}, got {real_str!r}"
            )
        return p
    if allow_image_file and stat.S_ISREG(st.st_mode):
        return p
    raise RepartitionError(
        f"SAFETY REFUSAL: Refusing {path_str!r} -> {real_str!r} "
        "(pass --allow-image-file only for offline image simulation/testing)"
    )


def parse_gpt_header(sector: bytes, label: str) -> dict:
    if len(sector) != SECTOR_SIZE:
        raise RepartitionError(f"{label}: expected {SECTOR_SIZE}-byte sector, got {len(sector)}")
    sig, rev, hdr_size, hdr_crc, reserved = struct.unpack_from("<8sIIII", sector, 0)
    if sig != GPT_SIGNATURE:
        raise RepartitionError(f"{label}: bad signature {sig!r}")
    if rev != GPT_REVISION or hdr_size < 92 or hdr_size > SECTOR_SIZE or reserved != 0:
        raise RepartitionError(f"{label}: invalid GPT header version/size/reserved")
    if _gpt_header_crc(sector) != hdr_crc:
        raise RepartitionError(f"{label}: GPT header CRC32 mismatch")
    (
        current_lba,
        backup_lba,
        first_usable,
        last_usable,
        disk_guid,
        entries_lba,
        num_entries,
        entry_size,
        entries_crc,
    ) = struct.unpack_from("<QQQQ16sQIII", sector, 24)
    return {
        "header_size": hdr_size,
        "header_crc": hdr_crc,
        "current_lba": current_lba,
        "backup_lba": backup_lba,
        "first_usable": first_usable,
        "last_usable": last_usable,
        "disk_guid": disk_guid,
        "disk_guid_str": str(uuid.UUID(bytes_le=disk_guid)).upper(),
        "entries_lba": entries_lba,
        "num_entries": num_entries,
        "entry_size": entry_size,
        "entries_crc": entries_crc,
        "entries_bytes": num_entries * entry_size,
    }


def _pread_exact(fd: int, offset: int, size: int) -> bytes:
    buf = bytearray()
    while len(buf) < size:
        chunk = os.pread(fd, size - len(buf), offset + len(buf))
        if not chunk:
            raise RepartitionError(f"Unexpected EOF reading {size} bytes at offset 0x{offset:x}")
        buf += chunk
    return bytes(buf)


def _pwrite_exact(fd: int, offset: int, data: bytes) -> None:
    written = 0
    while written < len(data):
        n = os.pwrite(fd, data[written:], offset + written)
        if n <= 0:
            raise RepartitionError(f"Short write at offset 0x{offset + written:x}")
        written += n


def _rebuild_header(orig_sector: bytes, new_entries_crc: int) -> bytes:
    buf = bytearray(orig_sector)
    struct.pack_into("<I", buf, 88, new_entries_crc)
    struct.pack_into("<I", buf, 16, 0)
    struct.pack_into("<I", buf, 16, _gpt_header_crc(bytes(buf)))
    return bytes(buf)


def _validate_entries_disjoint(entries: bytes, num_entries: int, first_usable: int, last_usable: int) -> list[dict]:
    parsed = []
    for idx in range(num_entries):
        e = entries[idx * GPT_ENTRY_SIZE:(idx + 1) * GPT_ENTRY_SIZE]
        if e[:16] == b"\x00" * 16:
            continue
        first, last, attrs = struct.unpack_from("<QQQ", e, 32)
        if first < first_usable or last > last_usable or first > last:
            raise RepartitionError(f"Entry {idx + 1} out of usable LBA bounds: {first}..{last}")
        for prev in parsed:
            if first <= prev["last_lba"] and prev["first_lba"] <= last:
                raise RepartitionError(
                    f"Entry {idx + 1} ({first}..{last}) overlaps entry {prev['number']} ({prev['first_lba']}..{prev['last_lba']})"
                )
        parsed.append(
            {
                "number": idx + 1,
                "name": _decode_gpt_name(e),
                "first_lba": first,
                "last_lba": last,
                "blocks": last - first + 1,
                "type_guid": str(uuid.UUID(bytes_le=e[0:16])).upper(),
                "unique_guid": str(uuid.UUID(bytes_le=e[16:32])).upper(),
                "attributes": attrs,
            }
        )
    return parsed


def _run_sgdisk_verify(target_path: Path) -> tuple[bool, str]:
    sgdisk = shutil.which("sgdisk")
    if sgdisk is None:
        return False, "sgdisk not installed"
    proc = subprocess.run([sgdisk, "--verify", str(target_path)], capture_output=True, text=True)
    output = (proc.stdout + proc.stderr).strip()
    if proc.returncode != 0 or "No problems found" not in output:
        raise RepartitionError(f"sgdisk --verify failed (rc={proc.returncode}):\n{output}")
    return True, output


def repartition_sda(
    target_path: Path,
    dry_run: bool = False,
    backup_dir: Path | None = None,
    force_overwrite_backup: bool = False,
    verify_sgdisk: bool = False,
) -> dict:
    """Repartition Ace 5 LUN 0 sda from 15 partitions into 16 partitions (userdata + ios_root)."""
    # Mathematical sanity checks on constants
    assert DUALBOOT_USERDATA_FIRST_LBA == STOCK_USERDATA_FIRST_LBA
    assert DUALBOOT_USERDATA_LAST_LBA - DUALBOOT_USERDATA_FIRST_LBA + 1 == DUALBOOT_USERDATA_BLOCKS
    assert DUALBOOT_IOS_ROOT_FIRST_LBA == DUALBOOT_USERDATA_LAST_LBA + 1
    assert DUALBOOT_IOS_ROOT_FIRST_LBA % 1024 == 0  # 4 MiB aligned
    assert DUALBOOT_IOS_ROOT_LAST_LBA - DUALBOOT_IOS_ROOT_FIRST_LBA + 1 == DUALBOOT_IOS_ROOT_BLOCKS
    assert DUALBOOT_IOS_ROOT_BLOCKS * SECTOR_SIZE == 32 * 1024 * 1024 * 1024
    assert DUALBOOT_IOS_ROOT_LAST_LBA <= EXPECTED_LAST_USABLE

    open_flags = os.O_RDONLY if dry_run else os.O_RDWR
    fd = os.open(str(target_path), open_flags)
    try:
        # Read primary GPT area (LBAs 0..5 = 6 sectors)
        pri_region = _pread_exact(fd, 0, EXPECTED_FIRST_USABLE * SECTOR_SIZE)
        lba0 = pri_region[0:SECTOR_SIZE]
        pri_hdr_sector = pri_region[SECTOR_SIZE:2 * SECTOR_SIZE]
        pri = parse_gpt_header(pri_hdr_sector, "primary sda GPT")

        if pri["current_lba"] != 1 or pri["backup_lba"] != EXPECTED_LAST_LBA:
            raise RepartitionError(
                f"Unexpected sda disk size: backup_lba={pri['backup_lba']} != {EXPECTED_LAST_LBA}"
            )
        if pri["first_usable"] != EXPECTED_FIRST_USABLE or pri["last_usable"] != EXPECTED_LAST_USABLE:
            raise RepartitionError(
                f"Unexpected usable LBA bounds: {pri['first_usable']}..{pri['last_usable']} "
                f"!= {EXPECTED_FIRST_USABLE}..{EXPECTED_LAST_USABLE}"
            )
        if pri["num_entries"] != EXPECTED_NUM_ENTRIES or pri["entry_size"] != GPT_ENTRY_SIZE or pri["entries_lba"] != EXPECTED_ENTRIES_LBA:
            raise RepartitionError(
                f"Unexpected sda GPT table geometry: n={pri['num_entries']} sz={pri['entry_size']} lba={pri['entries_lba']}"
            )

        pri_entries = pri_region[EXPECTED_ENTRIES_LBA * SECTOR_SIZE:EXPECTED_ENTRIES_LBA * SECTOR_SIZE + pri["entries_bytes"]]
        if _crc32(pri_entries) != pri["entries_crc"]:
            raise RepartitionError("Primary sda GPT entry array CRC32 mismatch")

        # Read backup GPT area (LBAs 61321211..61321215 = 5 sectors)
        bak_start_lba = EXPECTED_LAST_USABLE + 1
        bak_sectors = EXPECTED_LAST_LBA - bak_start_lba + 1  # 5
        bak_region = _pread_exact(fd, bak_start_lba * SECTOR_SIZE, bak_sectors * SECTOR_SIZE)
        bak_hdr_sector = bak_region[(EXPECTED_LAST_LBA - bak_start_lba) * SECTOR_SIZE:]
        bak = parse_gpt_header(bak_hdr_sector, "backup sda GPT")

        if bak["current_lba"] != EXPECTED_LAST_LBA or bak["backup_lba"] != 1:
            raise RepartitionError("Backup sda GPT LBA cross-link mismatch")
        if bak["disk_guid"] != pri["disk_guid"]:
            raise RepartitionError("Primary and Backup sda disk GUID mismatch")
        if bak["entries_lba"] < bak_start_lba or bak["entries_lba"] >= EXPECTED_LAST_LBA:
            raise RepartitionError(f"Backup sda entries_lba out of expected backup area: {bak['entries_lba']}")

        bak_entries_off = (bak["entries_lba"] - bak_start_lba) * SECTOR_SIZE
        bak_entries = bak_region[bak_entries_off:bak_entries_off + bak["entries_bytes"]]
        if _crc32(bak_entries) != bak["entries_crc"]:
            raise RepartitionError("Backup sda GPT entry array CRC32 mismatch")
        if pri_entries != bak_entries:
            raise RepartitionError("Primary and Backup sda GPT entry arrays differ; refusing repartition")

        # Validate existing stock Ace 5 sda1..sda15 layout
        existing = _validate_entries_disjoint(pri_entries, pri["num_entries"], pri["first_usable"], pri["last_usable"])
        if len(existing) != 15:
            raise RepartitionError(
                f"Expected exactly 15 stock partitions on sda (sda1..sda15), found {len(existing)}"
            )
        for idx, expected_name in enumerate(EXPECTED_STOCK_PREFIX_NAMES):
            pinfo = existing[idx]
            if pinfo["number"] != idx + 1 or pinfo["name"] != expected_name:
                raise RepartitionError(
                    f"Stock partition {idx + 1} mismatch: expected {expected_name!r}, got #{pinfo['number']} {pinfo['name']!r}"
                )
        if existing[13]["last_lba"] != EXPECTED_SDA14_LAST_LBA:
            raise RepartitionError(
                f"sda14 (super) last_lba={existing[13]['last_lba']} != {EXPECTED_SDA14_LAST_LBA}"
            )
        ud = existing[14]
        if ud["number"] != 15 or ud["name"] != "userdata":
            raise RepartitionError(f"Expected sda15 to be 'userdata', got #{ud['number']} {ud['name']!r}")
        if ud["first_lba"] != STOCK_USERDATA_FIRST_LBA or ud["last_lba"] != STOCK_USERDATA_LAST_LBA:
            raise RepartitionError(
                f"Unexpected stock userdata LBA bounds: {ud['first_lba']}..{ud['last_lba']} "
                f"(expected {STOCK_USERDATA_FIRST_LBA}..{STOCK_USERDATA_LAST_LBA})"
            )

        # Ensure entries 16..32 are completely empty
        if pri_entries[15 * GPT_ENTRY_SIZE:] != b"\x00" * ((EXPECTED_NUM_ENTRIES - 15) * GPT_ENTRY_SIZE):
            raise RepartitionError("Entries 16..32 on sda are not empty; refusing to overwrite")

        # Construct new entry table: entries 1..14 untouched, entry 15 shrunk, entry 16 created
        new_entries = bytearray(pri_entries)

        # Entry 15 (userdata): update ONLY last_lba from 61321210 -> 52931583
        struct.pack_into("<Q", new_entries, 14 * GPT_ENTRY_SIZE + 40, DUALBOOT_USERDATA_LAST_LBA)

        # Entry 16 (ios_root): exact 32.000 GiB, 4 MiB aligned, deterministic GUID
        ios_entry = (
            uuid.UUID(DUALBOOT_IOS_ROOT_TYPE_GUID).bytes_le
            + uuid.UUID(DUALBOOT_IOS_ROOT_UNIQUE_GUID).bytes_le
            + struct.pack("<QQQ", DUALBOOT_IOS_ROOT_FIRST_LBA, DUALBOOT_IOS_ROOT_LAST_LBA, 0)
            + _encode_gpt_name(DUALBOOT_IOS_ROOT_NAME)
        )
        assert len(ios_entry) == GPT_ENTRY_SIZE
        new_entries[15 * GPT_ENTRY_SIZE:16 * GPT_ENTRY_SIZE] = ios_entry
        new_entries_bytes = bytes(new_entries)

        # Hard assertion: sda1..sda14 are 100% BIT-FOR-BIT IDENTICAL!
        if new_entries_bytes[:14 * GPT_ENTRY_SIZE] != pri_entries[:14 * GPT_ENTRY_SIZE]:
            raise RepartitionError("INTERNAL ERROR: sda1..sda14 bytes changed!")
        # Hard assertion: sda15 Type GUID, Unique GUID, first_lba, attributes, name preserved!
        old_e15 = pri_entries[14 * GPT_ENTRY_SIZE:15 * GPT_ENTRY_SIZE]
        new_e15 = new_entries_bytes[14 * GPT_ENTRY_SIZE:15 * GPT_ENTRY_SIZE]
        if old_e15[:40] != new_e15[:40] or old_e15[48:] != new_e15[48:]:
            raise RepartitionError("INTERNAL ERROR: sda15 metadata outside last_lba changed!")

        new_parts = _validate_entries_disjoint(new_entries_bytes, pri["num_entries"], pri["first_usable"], pri["last_usable"])
        if len(new_parts) != 16:
            raise RepartitionError(f"Expected 16 partitions after repartition, got {len(new_parts)}")

        new_entries_crc = _crc32(new_entries_bytes)
        new_pri_hdr = _rebuild_header(pri_hdr_sector, new_entries_crc)
        new_bak_hdr = _rebuild_header(bak_hdr_sector, new_entries_crc)
        parse_gpt_header(new_pri_hdr, "new primary sda GPT")
        parse_gpt_header(new_bak_hdr, "new backup sda GPT")

        new_pri_region = bytearray(pri_region)
        new_pri_region[SECTOR_SIZE:2 * SECTOR_SIZE] = new_pri_hdr
        new_pri_region[EXPECTED_ENTRIES_LBA * SECTOR_SIZE:EXPECTED_ENTRIES_LBA * SECTOR_SIZE + len(new_entries_bytes)] = new_entries_bytes

        new_bak_region = bytearray(bak_region)
        new_bak_region[bak_entries_off:bak_entries_off + len(new_entries_bytes)] = new_entries_bytes
        new_bak_region[(EXPECTED_LAST_LBA - bak_start_lba) * SECTOR_SIZE:] = new_bak_hdr

        pre_crc32 = _crc32(lba0 + pri_hdr_sector)
        post_crc32 = _crc32(lba0 + new_pri_hdr)

        report = {
            "device": str(target_path),
            "disk_guid": pri["disk_guid_str"],
            "dry_run": dry_run,
            "modified": False,
            "sda1_to_sda14_bit_identical": True,
            "pre_repart_lba0_1_crc32": f"0x{pre_crc32:08x}",
            "post_repart_lba0_1_crc32": f"0x{post_crc32:08x}",
            "sda15_userdata": new_parts[14],
            "sda16_ios_root": new_parts[15],
            "new_entries_crc32": f"0x{new_entries_crc:08x}",
            "new_primary_header_crc32": f"0x{struct.unpack_from('<I', new_pri_hdr, 16)[0]:08x}",
            "new_backup_header_crc32": f"0x{struct.unpack_from('<I', new_bak_hdr, 16)[0]:08x}",
        }

        if backup_dir is not None:
            backup_dir.mkdir(parents=True, exist_ok=True)
            pri_stock_p = backup_dir / "sda_gpt_pri_stock.bin"
            bak_stock_p = backup_dir / "sda_gpt_bak_stock.bin"
            if not dry_run:
                for bp in (pri_stock_p, bak_stock_p):
                    if bp.exists() and not force_overwrite_backup:
                        raise RepartitionError(
                            f"Stock GPT backup already exists at {bp}; refusing to overwrite "
                            "(use a new --backup-dir or pass --force-overwrite-backup)"
                        )
                pri_stock_p.write_bytes(pri_region)
                bak_stock_p.write_bytes(bak_region)
                (backup_dir / "sda_gpt_pri_dualboot.bin").write_bytes(bytes(new_pri_region))
                (backup_dir / "sda_gpt_bak_dualboot.bin").write_bytes(bytes(new_bak_region))
                report["backup_files"] = {
                    "pri_stock": {"path": str(pri_stock_p), "sha256": _sha256(pri_region)},
                    "bak_stock": {"path": str(bak_stock_p), "sha256": _sha256(bak_region)},
                    "pri_dualboot": {"path": str(backup_dir / "sda_gpt_pri_dualboot.bin"), "sha256": _sha256(bytes(new_pri_region))},
                    "bak_dualboot": {"path": str(backup_dir / "sda_gpt_bak_dualboot.bin"), "sha256": _sha256(bytes(new_bak_region))},
                }

        if dry_run:
            return report

        # Write ONLY Primary GPT (LBA 1..2) and Backup GPT (bak_entries_lba & backup_lba); never touch LBA 0 MBR or sda1..14!
        _pwrite_exact(fd, EXPECTED_ENTRIES_LBA * SECTOR_SIZE, new_entries_bytes)
        _pwrite_exact(fd, 1 * SECTOR_SIZE, new_pri_hdr)
        _pwrite_exact(fd, bak["entries_lba"] * SECTOR_SIZE, new_entries_bytes)
        _pwrite_exact(fd, EXPECTED_LAST_LBA * SECTOR_SIZE, new_bak_hdr)
        os.fsync(fd)

        # Readback verification
        rb_pri = _pread_exact(fd, 0, EXPECTED_FIRST_USABLE * SECTOR_SIZE)
        rb_bak = _pread_exact(fd, bak_start_lba * SECTOR_SIZE, bak_sectors * SECTOR_SIZE)
        if rb_pri != bytes(new_pri_region) or rb_bak != bytes(new_bak_region):
            raise RepartitionError("CRITICAL: Post-write readback mismatch on sda GPT!")
        if _crc32(rb_pri[:2 * SECTOR_SIZE]) != post_crc32:
            raise RepartitionError("CRITICAL: Post-write LBA 0..1 CRC32 mismatch!")

        report["modified"] = True
        report["readback_verified"] = True
    finally:
        os.close(fd)

    if verify_sgdisk:
        ran, out = _run_sgdisk_verify(target_path)
        report["sgdisk_verified"] = ran
        report["sgdisk_output"] = out
    return report


def rollback_sda(target_path: Path, backup_dir: Path, dry_run: bool = False, verify_sgdisk: bool = False) -> dict:
    """Restore sda_gpt_pri_stock.bin and sda_gpt_bak_stock.bin back to sda with strict safety checks."""
    pri_stock_p = backup_dir / "sda_gpt_pri_stock.bin"
    bak_stock_p = backup_dir / "sda_gpt_bak_stock.bin"
    if not pri_stock_p.is_file() or not bak_stock_p.is_file():
        raise RepartitionError(f"Missing stock GPT backup files in {backup_dir}")

    pri_stock = pri_stock_p.read_bytes()
    bak_stock = bak_stock_p.read_bytes()
    bak_start_lba = EXPECTED_LAST_USABLE + 1
    bak_sectors = EXPECTED_LAST_LBA - bak_start_lba + 1

    if len(pri_stock) != EXPECTED_FIRST_USABLE * SECTOR_SIZE:
        raise RepartitionError(f"Invalid sda_gpt_pri_stock.bin length: {len(pri_stock)}")
    if len(bak_stock) != bak_sectors * SECTOR_SIZE:
        raise RepartitionError(f"Invalid sda_gpt_bak_stock.bin length: {len(bak_stock)}")

    pri_b = parse_gpt_header(pri_stock[SECTOR_SIZE:2 * SECTOR_SIZE], "backup-file primary GPT")
    bak_b = parse_gpt_header(bak_stock[(EXPECTED_LAST_LBA - bak_start_lba) * SECTOR_SIZE:], "backup-file backup GPT")
    if pri_b["disk_guid"] != bak_b["disk_guid"] or pri_b["entries_crc"] != bak_b["entries_crc"]:
        raise RepartitionError("Stock backup primary and backup GPT files are inconsistent")

    pri_b_entries = pri_stock[EXPECTED_ENTRIES_LBA * SECTOR_SIZE:EXPECTED_ENTRIES_LBA * SECTOR_SIZE + pri_b["entries_bytes"]]
    if _crc32(pri_b_entries) != pri_b["entries_crc"]:
        raise RepartitionError("Stock backup primary entry array CRC32 mismatch")

    open_flags = os.O_RDONLY if dry_run else os.O_RDWR
    fd = os.open(str(target_path), open_flags)
    try:
        cur_pri = _pread_exact(fd, 0, EXPECTED_FIRST_USABLE * SECTOR_SIZE)
        cur_hdr = parse_gpt_header(cur_pri[SECTOR_SIZE:2 * SECTOR_SIZE], "current sda primary GPT")
        if cur_hdr["disk_guid"] != pri_b["disk_guid"]:
            raise RepartitionError(
                f"SAFETY REFUSAL: Disk GUID mismatch (current={cur_hdr['disk_guid_str']}, backup={pri_b['disk_guid_str']})"
            )
        cur_entries = cur_pri[EXPECTED_ENTRIES_LBA * SECTOR_SIZE:EXPECTED_ENTRIES_LBA * SECTOR_SIZE + cur_hdr["entries_bytes"]]
        if cur_entries[:14 * GPT_ENTRY_SIZE] != pri_b_entries[:14 * GPT_ENTRY_SIZE]:
            raise RepartitionError("SAFETY REFUSAL: sda1..sda14 entries differ between current disk and stock backup!")

        restored_crc = _crc32(pri_stock[:2 * SECTOR_SIZE])
        report = {
            "action": "rollback",
            "device": str(target_path),
            "disk_guid": pri_b["disk_guid_str"],
            "dry_run": dry_run,
            "modified": False,
            "restored_lba0_1_crc32": f"0x{restored_crc:08x}",
            "pri_stock_sha256": _sha256(pri_stock),
            "bak_stock_sha256": _sha256(bak_stock),
        }
        if dry_run:
            return report

        _pwrite_exact(fd, 0, pri_stock)
        _pwrite_exact(fd, bak_start_lba * SECTOR_SIZE, bak_stock)
        os.fsync(fd)

        rb_pri = _pread_exact(fd, 0, EXPECTED_FIRST_USABLE * SECTOR_SIZE)
        rb_bak = _pread_exact(fd, bak_start_lba * SECTOR_SIZE, bak_sectors * SECTOR_SIZE)
        if rb_pri != pri_stock or rb_bak != bak_stock:
            raise RepartitionError("CRITICAL: Post-rollback readback verification mismatch!")

        report["modified"] = True
        report["readback_verified"] = True
    finally:
        os.close(fd)

    if verify_sgdisk:
        ran, out = _run_sgdisk_verify(target_path)
        report["sgdisk_verified"] = ran
        report["sgdisk_output"] = out
    return report


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument(
        "--device",
        default=ALLOWED_LIVE_DEVICE,
        help=f"Target LUN-0 device (default: {ALLOWED_LIVE_DEVICE}; other block devices rejected)",
    )
    p.add_argument("--dry-run", action="store_true", help="Validate and compute post-repartition CRC32 without writing")
    p.add_argument("--backup-dir", type=Path, default=None, help="Directory for stock & dual-boot GPT binary backups")
    p.add_argument("--rollback", action="store_true", help="Restore sda_gpt_pri_stock.bin & sda_gpt_bak_stock.bin from --backup-dir")
    p.add_argument("--force-overwrite-backup", action="store_true", help="Allow overwriting existing stock GPT backup files")
    p.add_argument("--verify-sgdisk", action="store_true", help="Run read-only sgdisk --verify after writing")
    p.add_argument("--json-out", type=Path, default=None, help="Optional path to write JSON report")
    p.add_argument(
        "--allow-image-file",
        action="store_true",
        help="Allow operating on a regular disk image file for offline simulation/testing",
    )
    args = p.parse_args()
    try:
        target = validate_target_path(args.device, allow_image_file=args.allow_image_file)
        if args.rollback:
            if args.backup_dir is None:
                raise RepartitionError("--rollback requires --backup-dir")
            report = rollback_sda(target, args.backup_dir, dry_run=args.dry_run, verify_sgdisk=args.verify_sgdisk)
        else:
            report = repartition_sda(
                target,
                dry_run=args.dry_run,
                backup_dir=args.backup_dir,
                force_overwrite_backup=args.force_overwrite_backup,
                verify_sgdisk=args.verify_sgdisk,
            )
    except RepartitionError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    text = json.dumps(report, indent=2)
    if args.json_out is not None:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(text + "\n")
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
