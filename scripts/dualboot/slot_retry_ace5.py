#!/usr/bin/env python3
"""Hardened LUN-4 (sde) single-trial boot_b tries=1 helper for OnePlus Ace 5 (giulia / PKG110).

Modeled after nx789j-hakios-ios26's slot_retry.py with inverted slots:
  - Slot A (boot_a) = untouched stock ColorOS 16 (fallback / recovery safety net)
  - Slot B (boot_b) = iOS 16 single-trial boot slot

Safety invariants enforced before ANY write:
  1. Strictly restricts live device access to /dev/block/sde (LUN 4) and
     explicitly blocks /dev/block/sdf (LUN 5) and all other LUNs.
  2. Verifies Primary & Backup 4096-byte-sector GPT header CRCs, entry array
     CRCs, cross-links, and identical Primary/Backup entry tables before edits.
  3. Asserts boot_a has SUCCESSFUL=1 (bit 54) and UNBOOTABLE=0 (bit 55).
  4. Asserts boot_b has ACTIVE=1 (bit 50), SUCCESSFUL=0, UNBOOTABLE=0, and
     tries_remaining >= 1 (bits 53:51).
  5. Modifies ONLY boot_b's bits [53:51] to tries (default 1) and recomputes
     Entry & Header CRC32s on both Primary and Backup GPTs.
  6. Performs an exact byte-level diff check proving ZERO unrelated bytes change
     in either the Primary or Backup GPT before writing, then fsyncs and
     verifies exact readback after writing.
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import stat
import struct
import sys
import zlib

SECTOR_SIZE = 4096
GPT_SIGNATURE = b"EFI PART"
GPT_REVISION = 0x00010000
GPT_ENTRY_SIZE = 128

# Verified from OnePlus Ace 5 abl_a.img (LinuxLoader.efi @0x1796c..0x17988)
ATTR_ACTIVE = 1 << 50
ATTR_TRIES_SHIFT = 51
ATTR_TRIES_MASK = 0x7 << ATTR_TRIES_SHIFT
ATTR_SUCCESSFUL = 1 << 54
ATTR_UNBOOTABLE = 1 << 55

ALLOWED_LIVE_DEVICE = "/dev/block/sde"
FORBIDDEN_LUN_TOKENS = ("sdf", "sdb", "sdc", "sdd", "sda")


class SlotRetryError(RuntimeError):
    """Raised when any hardware safety invariant or GPT check fails."""


def validate_device_path(path_str: str, allow_image_file: bool = False) -> Path:
    """Enforce strict LUN-4 (/dev/block/sde) allowlist and explicitly block LUN 5 (sdf)."""
    raw_name = Path(path_str).name.lower()
    real_str = os.path.realpath(path_str)
    real_name = Path(real_str).name.lower()

    # Explicitly reject LUN 5 (/dev/block/sdf) regardless of flags!
    if "sdf" in raw_name or "sdf" in real_name or "/dev/block/sdf" in path_str.lower() or "/dev/block/sdf" in real_str.lower():
        raise SlotRetryError(
            f"SAFETY REFUSAL: LUN 5 baseband/EFS device ({path_str!r} -> {real_str!r}) is permanently forbidden!"
        )

    p = Path(real_str)
    if not p.exists():
        raise SlotRetryError(f"Target path does not exist: {path_str!r}")

    st = p.stat()
    if stat.S_ISBLK(st.st_mode):
        if real_str != ALLOWED_LIVE_DEVICE:
            raise SlotRetryError(
                f"SAFETY REFUSAL: Live block device must resolve strictly to {ALLOWED_LIVE_DEVICE}, "
                f"got {path_str!r} -> {real_str!r}"
            )
        return p

    if allow_image_file and stat.S_ISREG(st.st_mode):
        for tok in FORBIDDEN_LUN_TOKENS:
            if real_name == tok or raw_name == tok:
                raise SlotRetryError(
                    f"SAFETY REFUSAL: Refusing target matching forbidden LUN name {tok!r}: {path_str!r}"
                )
        return p

    raise SlotRetryError(
        f"SAFETY REFUSAL: Refusing non-{ALLOWED_LIVE_DEVICE} path {path_str!r} -> {real_str!r} "
        "(pass --allow-image-file only for offline regular-file testing)"
    )


def _crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _gpt_header_crc(header_sector: bytes) -> int:
    hdr_size = struct.unpack_from("<I", header_sector, 12)[0]
    buf = bytearray(header_sector[:hdr_size])
    buf[16:20] = b"\x00\x00\x00\x00"
    return _crc32(bytes(buf))


def parse_gpt_header(sector: bytes, label: str) -> dict:
    if len(sector) != SECTOR_SIZE:
        raise SlotRetryError(f"{label}: expected {SECTOR_SIZE}-byte sector, got {len(sector)}")
    sig, rev, hdr_size, hdr_crc, reserved = struct.unpack_from("<8sIIII", sector, 0)
    if sig != GPT_SIGNATURE:
        raise SlotRetryError(f"{label}: invalid GPT signature {sig!r}")
    if rev != GPT_REVISION or hdr_size < 92 or hdr_size > SECTOR_SIZE or reserved != 0:
        raise SlotRetryError(f"{label}: invalid GPT header version/size/reserved")
    calc_crc = _gpt_header_crc(sector)
    if calc_crc != hdr_crc:
        raise SlotRetryError(f"{label}: header CRC mismatch (stored=0x{hdr_crc:08x}, calc=0x{calc_crc:08x})")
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
    if entry_size != GPT_ENTRY_SIZE or num_entries == 0 or num_entries > 1024:
        raise SlotRetryError(f"{label}: unsupported GPT entry geometry (n={num_entries}, sz={entry_size})")
    return {
        "header_size": hdr_size,
        "header_crc": hdr_crc,
        "current_lba": current_lba,
        "backup_lba": backup_lba,
        "first_usable": first_usable,
        "last_usable": last_usable,
        "disk_guid": disk_guid,
        "entries_lba": entries_lba,
        "num_entries": num_entries,
        "entry_size": entry_size,
        "entries_crc": entries_crc,
        "entries_bytes": num_entries * entry_size,
    }


def decode_entry_name(entry: bytes) -> str:
    raw = entry[56:128]
    text = raw.decode("utf-16le", errors="strict")
    return text.split("\x00", 1)[0]


def decode_slot_attrs(attr: int) -> dict:
    return {
        "raw_hex": f"0x{attr:016x}",
        "active": bool(attr & ATTR_ACTIVE),
        "tries": (attr & ATTR_TRIES_MASK) >> ATTR_TRIES_SHIFT,
        "successful": bool(attr & ATTR_SUCCESSFUL),
        "unbootable": bool(attr & ATTR_UNBOOTABLE),
    }


def _pread_exact(fd: int, offset: int, size: int) -> bytes:
    chunks = bytearray()
    while len(chunks) < size:
        chunk = os.pread(fd, size - len(chunks), offset + len(chunks))
        if not chunk:
            raise SlotRetryError(f"Unexpected EOF reading {size} bytes at offset 0x{offset:x}")
        chunks += chunk
    return bytes(chunks)


def _pwrite_exact(fd: int, offset: int, data: bytes) -> None:
    written = 0
    while written < len(data):
        n = os.pwrite(fd, data[written:], offset + written)
        if n <= 0:
            raise SlotRetryError(f"Short write at offset 0x{offset + written:x}")
        written += n


def _find_unique_entry(entries: bytes, num_entries: int, target_name: str) -> tuple[int, bytes]:
    matches = []
    for idx in range(num_entries):
        off = idx * GPT_ENTRY_SIZE
        entry = entries[off:off + GPT_ENTRY_SIZE]
        if entry[:16] == b"\x00" * 16:
            continue
        if decode_entry_name(entry) == target_name:
            matches.append((idx, entry))
    if len(matches) != 1:
        raise SlotRetryError(f"Expected exactly 1 GPT entry named {target_name!r}, found {len(matches)}")
    return matches[0]


def _rebuild_header(orig_sector: bytes, new_entries_crc: int) -> bytes:
    buf = bytearray(orig_sector)
    struct.pack_into("<I", buf, 88, new_entries_crc)
    struct.pack_into("<I", buf, 16, 0)
    new_hdr_crc = _gpt_header_crc(bytes(buf))
    struct.pack_into("<I", buf, 16, new_hdr_crc)
    return bytes(buf)


def _diff_offsets(old: bytes, new: bytes) -> list[int]:
    if len(old) != len(new):
        raise SlotRetryError("Internal diff length mismatch")
    return [i for i, (a, b) in enumerate(zip(old, new)) if a != b]


def inspect_or_arm_slot_b(
    target_path: Path,
    tries: int = 1,
    dry_run: bool = False,
    inspect_only: bool = False,
) -> dict:
    """Inspect sde GPT or arm boot_b tries_remaining with full CRC & byte-diff verification."""
    if not inspect_only and not (1 <= tries <= 3):
        raise SlotRetryError(f"tries must be in 1..3 (recommended: 1), got {tries}")

    open_flags = os.O_RDONLY if (dry_run or inspect_only) else os.O_RDWR
    fd = os.open(str(target_path), open_flags)
    try:
        pri_hdr_sector = _pread_exact(fd, 1 * SECTOR_SIZE, SECTOR_SIZE)
        pri = parse_gpt_header(pri_hdr_sector, "primary GPT")
        if pri["current_lba"] != 1:
            raise SlotRetryError(f"Primary GPT current_lba={pri['current_lba']} != 1")

        entries_sectors = (pri["entries_bytes"] + SECTOR_SIZE - 1) // SECTOR_SIZE
        pri_entries_raw = _pread_exact(fd, pri["entries_lba"] * SECTOR_SIZE, entries_sectors * SECTOR_SIZE)
        pri_entries = pri_entries_raw[:pri["entries_bytes"]]
        if _crc32(pri_entries) != pri["entries_crc"]:
            raise SlotRetryError("Primary GPT entry array CRC32 mismatch")

        bak_hdr_sector = _pread_exact(fd, pri["backup_lba"] * SECTOR_SIZE, SECTOR_SIZE)
        bak = parse_gpt_header(bak_hdr_sector, "backup GPT")
        if bak["current_lba"] != pri["backup_lba"] or bak["backup_lba"] != 1:
            raise SlotRetryError("Primary and Backup GPT LBA cross-links do not match")
        if bak["num_entries"] != pri["num_entries"] or bak["entry_size"] != pri["entry_size"]:
            raise SlotRetryError("Primary and Backup GPT entry table dimensions differ")
        if bak["disk_guid"] != pri["disk_guid"]:
            raise SlotRetryError("Primary and Backup GPT disk GUIDs differ")

        bak_entries_raw = _pread_exact(fd, bak["entries_lba"] * SECTOR_SIZE, entries_sectors * SECTOR_SIZE)
        bak_entries = bak_entries_raw[:bak["entries_bytes"]]
        if _crc32(bak_entries) != bak["entries_crc"]:
            raise SlotRetryError("Backup GPT entry array CRC32 mismatch")
        if pri_entries != bak_entries:
            raise SlotRetryError("Primary and Backup GPT entry arrays are out of sync; refusing edit")

        idx_a, ent_a = _find_unique_entry(pri_entries, pri["num_entries"], "boot_a")
        idx_b, ent_b = _find_unique_entry(pri_entries, pri["num_entries"], "boot_b")

        attr_a = struct.unpack_from("<Q", ent_a, 48)[0]
        attr_b = struct.unpack_from("<Q", ent_b, 48)[0]
        info_a = decode_slot_attrs(attr_a)
        info_b = decode_slot_attrs(attr_b)

        result = {
            "device": str(target_path),
            "primary_header_lba": pri["current_lba"],
            "backup_header_lba": bak["current_lba"],
            "boot_a_index": idx_a + 1,
            "boot_b_index": idx_b + 1,
            "boot_a": info_a,
            "boot_b_before": info_b,
            "dry_run": dry_run,
            "inspect_only": inspect_only,
            "modified": False,
        }

        if inspect_only:
            result["boot_a_fallback_safe"] = bool(info_a["successful"] and not info_a["unbootable"])
            return result

        # Mandatory safety gate 1: boot_a MUST be a known-good Android fallback slot!
        if not (attr_a & ATTR_SUCCESSFUL) or (attr_a & ATTR_UNBOOTABLE):
            raise SlotRetryError(
                f"SAFETY REFUSAL: boot_a is NOT a safe fallback slot "
                f"(SUCCESSFUL={info_a['successful']}, UNBOOTABLE={info_a['unbootable']}, attr={info_a['raw_hex']}). "
                "Refusing to arm boot_b single-trial!"
            )

        # Mandatory safety gate 2: boot_b MUST be ACTIVE, NOT SUCCESSFUL, NOT UNBOOTABLE, tries >= 1
        if not (attr_b & ATTR_ACTIVE):
            raise SlotRetryError(
                f"SAFETY REFUSAL: boot_b is NOT marked ACTIVE (attr={info_b['raw_hex']}). "
                "Call IBootControl::setActiveBootSlot(1) first!"
            )
        if (attr_b & ATTR_SUCCESSFUL) or (attr_b & ATTR_UNBOOTABLE):
            raise SlotRetryError(
                f"SAFETY REFUSAL: boot_b has unexpected flags "
                f"(SUCCESSFUL={info_b['successful']}, UNBOOTABLE={info_b['unbootable']}, attr={info_b['raw_hex']})."
            )
        if info_b["tries"] < 1:
            raise SlotRetryError(
                f"SAFETY REFUSAL: boot_b tries_remaining is already 0 (attr={info_b['raw_hex']})."
            )

        new_attr_b = (attr_b & ~ATTR_TRIES_MASK) | ((tries & 0x7) << ATTR_TRIES_SHIFT)
        new_pri_entries_raw = bytearray(pri_entries_raw)
        b_attr_off = idx_b * GPT_ENTRY_SIZE + 48
        struct.pack_into("<Q", new_pri_entries_raw, b_attr_off, new_attr_b)
        new_pri_entries = bytes(new_pri_entries_raw[:pri["entries_bytes"]])

        new_bak_entries_raw = bytearray(bak_entries_raw)
        struct.pack_into("<Q", new_bak_entries_raw, b_attr_off, new_attr_b)

        new_entries_crc = _crc32(new_pri_entries)
        new_pri_hdr = _rebuild_header(pri_hdr_sector, new_entries_crc)
        new_bak_hdr = _rebuild_header(bak_hdr_sector, new_entries_crc)

        # Verify surgical byte-diff BEFORE touching storage!
        allowed_entry_offsets = set(range(b_attr_off, b_attr_off + 8))
        allowed_hdr_offsets = set(range(16, 20)) | set(range(88, 92))

        pri_ent_diff = _diff_offsets(pri_entries_raw, bytes(new_pri_entries_raw))
        bak_ent_diff = _diff_offsets(bak_entries_raw, bytes(new_bak_entries_raw))
        pri_hdr_diff = _diff_offsets(pri_hdr_sector, new_pri_hdr)
        bak_hdr_diff = _diff_offsets(bak_hdr_sector, new_bak_hdr)

        if not set(pri_ent_diff).issubset(allowed_entry_offsets):
            raise SlotRetryError(f"Internal safety abort: unexpected primary entry byte diffs {pri_ent_diff}")
        if not set(bak_ent_diff).issubset(allowed_entry_offsets):
            raise SlotRetryError(f"Internal safety abort: unexpected backup entry byte diffs {bak_ent_diff}")
        if not set(pri_hdr_diff).issubset(allowed_hdr_offsets):
            raise SlotRetryError(f"Internal safety abort: unexpected primary header byte diffs {pri_hdr_diff}")
        if not set(bak_hdr_diff).issubset(allowed_hdr_offsets):
            raise SlotRetryError(f"Internal safety abort: unexpected backup header byte diffs {bak_hdr_diff}")

        # Sanity-parse rebuilt headers before write
        parse_gpt_header(new_pri_hdr, "rebuilt primary GPT")
        parse_gpt_header(new_bak_hdr, "rebuilt backup GPT")

        result["boot_b_after"] = decode_slot_attrs(new_attr_b)
        result["byte_diffs"] = {
            "primary_entries_offsets": pri_ent_diff,
            "backup_entries_offsets": bak_ent_diff,
            "primary_header_offsets": pri_hdr_diff,
            "backup_header_offsets": bak_hdr_diff,
        }
        result["new_entries_crc32"] = f"0x{new_entries_crc:08x}"

        if dry_run:
            return result

        # Write Primary GPT, then Backup GPT, then fsync and verify exact readback
        _pwrite_exact(fd, pri["entries_lba"] * SECTOR_SIZE, bytes(new_pri_entries_raw))
        _pwrite_exact(fd, 1 * SECTOR_SIZE, new_pri_hdr)
        _pwrite_exact(fd, bak["entries_lba"] * SECTOR_SIZE, bytes(new_bak_entries_raw))
        _pwrite_exact(fd, bak["current_lba"] * SECTOR_SIZE, new_bak_hdr)
        os.fsync(fd)

        # Readback verification
        rb_pri_hdr = _pread_exact(fd, 1 * SECTOR_SIZE, SECTOR_SIZE)
        rb_pri_ent = _pread_exact(fd, pri["entries_lba"] * SECTOR_SIZE, entries_sectors * SECTOR_SIZE)
        rb_bak_hdr = _pread_exact(fd, bak["current_lba"] * SECTOR_SIZE, SECTOR_SIZE)
        rb_bak_ent = _pread_exact(fd, bak["entries_lba"] * SECTOR_SIZE, entries_sectors * SECTOR_SIZE)
        if (
            rb_pri_hdr != new_pri_hdr
            or rb_pri_ent != bytes(new_pri_entries_raw)
            or rb_bak_hdr != new_bak_hdr
            or rb_bak_ent != bytes(new_bak_entries_raw)
        ):
            raise SlotRetryError("CRITICAL: Post-write readback verification mismatch on sde GPT!")

        result["modified"] = True
        result["readback_verified"] = True
        return result
    finally:
        os.close(fd)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument(
        "--device",
        default=ALLOWED_LIVE_DEVICE,
        help=f"Target LUN-4 block device (default: {ALLOWED_LIVE_DEVICE}; all other block devices rejected)",
    )
    p.add_argument(
        "--tries",
        type=int,
        default=1,
        help="tries_remaining value for boot_b bits [53:51] (default: 1 for single-trial auto-fallback)",
    )
    p.add_argument("--dry-run", action="store_true", help="Validate and compute byte diffs without writing")
    p.add_argument("--inspect", action="store_true", help="Read-only inspection of boot_a/boot_b GPT attributes")
    p.add_argument(
        "--allow-image-file",
        action="store_true",
        help="Allow operating on a regular disk image file for offline tests (never unlocks other block devices)",
    )
    args = p.parse_args()
    try:
        target = validate_device_path(args.device, allow_image_file=args.allow_image_file)
        report = inspect_or_arm_slot_b(
            target,
            tries=args.tries,
            dry_run=args.dry_run,
            inspect_only=args.inspect,
        )
    except SlotRetryError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
