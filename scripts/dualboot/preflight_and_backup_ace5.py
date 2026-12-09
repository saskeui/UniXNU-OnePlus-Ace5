#!/usr/bin/env python3
"""Strictly read-only Slot B firmware preflight verifier & SHA-256 golden backup tool
for OnePlus Ace 5 (giulia / PKG110, SM8650).

ZERO device writes: never opens any /dev/block/* path for writing and never
invokes fastboot, sgdisk, dd of=/dev/..., or IBootControl.

Preflight Gate Checks (ALL must pass before Slot B dual-boot is permitted):
  - xbl_b         : ELF magic (\\x7fELF)
  - abl_b         : ELF magic (\\x7fELF)
  - tz_b          : ELF magic (\\x7fELF)
  - hyp_b         : ELF magic (\\x7fELF)
  - uefi_b        : non-zero content (not all 0x00 and not all 0xFF)
  - vendor_boot_b : "VNDRBOOT" magic
  - vbmeta_b      : "AVB0" magic
  - dtbo_b        : 0xd7b7ab1e (\\xd7\\xb7\\xab\\x1e) DTBO magic
  - boot_a (sde)  : GPT attributes SUCCESSFUL=1 (bit 54) AND UNBOOTABLE=0 (bit 55)
  - sda & sde GPT : Valid Primary & Backup GPT header + entry array CRC32s

Golden Backup (when --backup-dir is supplied):
  - Pulls all Slot A & Slot B boot partitions + raw sda/sde Primary & Backup GPTs
  - Verifies every pulled file against source SHA-256 and writes manifest.json + SHA256SUMS.txt
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zlib

SECTOR_SIZE = 4096
GPT_SIGNATURE = b"EFI PART"
GPT_REVISION = 0x00010000
GPT_ENTRY_SIZE = 128

ATTR_ACTIVE = 1 << 50
ATTR_TRIES_SHIFT = 51
ATTR_TRIES_MASK = 0x7 << ATTR_TRIES_SHIFT
ATTR_SUCCESSFUL = 1 << 54
ATTR_UNBOOTABLE = 1 << 55

# Mandatory Slot B firmware & boot metadata checks (strictly read-only)
SLOT_B_CHECKS = (
    ("xbl_b", "/dev/block/by-name/xbl_b", "magic", b"\x7fELF", "ELF"),
    ("abl_b", "/dev/block/by-name/abl_b", "magic", b"\x7fELF", "ELF"),
    ("tz_b", "/dev/block/by-name/tz_b", "magic", b"\x7fELF", "ELF"),
    ("hyp_b", "/dev/block/by-name/hyp_b", "magic", b"\x7fELF", "ELF"),
    ("uefi_b", "/dev/block/by-name/uefi_b", "nonzero", b"", "non-zero payload"),
    ("vendor_boot_b", "/dev/block/by-name/vendor_boot_b", "magic", b"VNDRBOOT", "VNDRBOOT"),
    ("vbmeta_b", "/dev/block/by-name/vbmeta_b", "magic", b"AVB0", "AVB0"),
    ("dtbo_b", "/dev/block/by-name/dtbo_b", "magic", b"\xd7\xb7\xab\x1e", "0xd7b7ab1e"),
)

# Slot A/B boot partitions included in golden backup (NEVER touches LUN 5 / persist / xbl / abl / tz / hyp)
BACKUP_PARTITIONS = (
    "boot_a",
    "boot_b",
    "vendor_boot_a",
    "vendor_boot_b",
    "init_boot_a",
    "init_boot_b",
    "vbmeta_a",
    "vbmeta_b",
    "dtbo_a",
    "dtbo_b",
    "vbmeta_system_a",
    "vbmeta_system_b",
    "vbmeta_vendor_a",
    "vbmeta_vendor_b",
)

SDA_EXPECTED_LAST_LBA = 61321215
SDE_EXPECTED_LAST_LBA = 1013759


class PreflightError(RuntimeError):
    """Raised on I/O error or failed hardware safety gate."""


def _crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _gpt_header_crc(sector: bytes) -> int:
    hdr_size = struct.unpack_from("<I", sector, 12)[0]
    buf = bytearray(sector[:hdr_size])
    buf[16:20] = b"\x00\x00\x00\x00"
    return _crc32(bytes(buf))


def parse_gpt_header(sector: bytes, label: str) -> dict:
    if len(sector) != SECTOR_SIZE:
        raise PreflightError(f"{label}: expected {SECTOR_SIZE} B sector, got {len(sector)}")
    sig, rev, hdr_size, hdr_crc, reserved = struct.unpack_from("<8sIIII", sector, 0)
    if sig != GPT_SIGNATURE or rev != GPT_REVISION or hdr_size < 92 or hdr_size > SECTOR_SIZE or reserved != 0:
        raise PreflightError(f"{label}: invalid GPT header signature/version/size")
    if _gpt_header_crc(sector) != hdr_crc:
        raise PreflightError(f"{label}: GPT header CRC32 mismatch")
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
        raise PreflightError(f"{label}: unsupported GPT entry layout (n={num_entries}, sz={entry_size})")
    return {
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


def _decode_gpt_name(entry: bytes) -> str:
    return entry[56:128].decode("utf-16le", errors="strict").split("\x00", 1)[0]


def verify_gpt_pair(pri_region: bytes, bak_region: bytes, label: str, expected_last_lba: int) -> tuple[dict, bytes]:
    """Verify Primary + Backup GPT header/entry CRCs and return (summary, primary_entries)."""
    if len(pri_region) < 3 * SECTOR_SIZE:
        raise PreflightError(f"{label}: primary GPT dump too short ({len(pri_region)} B)")
    pri = parse_gpt_header(pri_region[SECTOR_SIZE:2 * SECTOR_SIZE], f"{label} primary GPT")
    if pri["current_lba"] != 1 or pri["backup_lba"] != expected_last_lba:
        raise PreflightError(f"{label}: unexpected backup_lba={pri['backup_lba']} != {expected_last_lba}")
    ent_off = pri["entries_lba"] * SECTOR_SIZE
    pri_entries = pri_region[ent_off:ent_off + pri["entries_bytes"]]
    if len(pri_entries) != pri["entries_bytes"] or _crc32(pri_entries) != pri["entries_crc"]:
        raise PreflightError(f"{label}: primary GPT entry array CRC32 mismatch")

    bak_start_lba = pri["last_usable"] + 1
    bak_hdr_off = (pri["backup_lba"] - bak_start_lba) * SECTOR_SIZE
    if len(bak_region) < bak_hdr_off + SECTOR_SIZE:
        raise PreflightError(f"{label}: backup GPT dump too short ({len(bak_region)} B)")
    bak = parse_gpt_header(bak_region[bak_hdr_off:bak_hdr_off + SECTOR_SIZE], f"{label} backup GPT")
    if bak["current_lba"] != pri["backup_lba"] or bak["backup_lba"] != 1 or bak["disk_guid"] != pri["disk_guid"]:
        raise PreflightError(f"{label}: backup GPT cross-link/GUID mismatch")
    bak_ent_off = (bak["entries_lba"] - bak_start_lba) * SECTOR_SIZE
    bak_entries = bak_region[bak_ent_off:bak_ent_off + bak["entries_bytes"]]
    if len(bak_entries) != bak["entries_bytes"] or _crc32(bak_entries) != bak["entries_crc"]:
        raise PreflightError(f"{label}: backup GPT entry array CRC32 mismatch")
    if pri_entries != bak_entries:
        raise PreflightError(f"{label}: primary and backup GPT entry arrays differ")

    lba0_1_crc = _crc32(pri_region[:2 * SECTOR_SIZE])
    summary = {
        "disk": label,
        "last_lba": pri["backup_lba"],
        "first_usable": pri["first_usable"],
        "last_usable": pri["last_usable"],
        "num_entries": pri["num_entries"],
        "lba0_1_crc32": f"0x{lba0_1_crc:08x}",
        "primary_and_backup_crc_ok": True,
    }
    return summary, pri_entries


def inspect_boot_a_from_sde_entries(entries: bytes, num_entries: int) -> dict:
    """Verify boot_a has SUCCESSFUL=1 and UNBOOTABLE=0 in LUN-4 sde GPT."""
    matches = []
    for idx in range(num_entries):
        e = entries[idx * GPT_ENTRY_SIZE:(idx + 1) * GPT_ENTRY_SIZE]
        if e[:16] == b"\x00" * 16:
            continue
        if _decode_gpt_name(e) == "boot_a":
            matches.append((idx + 1, struct.unpack_from("<Q", e, 48)[0]))
    if len(matches) != 1:
        raise PreflightError(f"Expected exactly 1 'boot_a' entry in sde GPT, found {len(matches)}")
    part_num, attr = matches[0]
    info = {
        "partition_number": part_num,
        "raw_attr_hex": f"0x{attr:016x}",
        "active": bool(attr & ATTR_ACTIVE),
        "tries": (attr & ATTR_TRIES_MASK) >> ATTR_TRIES_SHIFT,
        "successful": bool(attr & ATTR_SUCCESSFUL),
        "unbootable": bool(attr & ATTR_UNBOOTABLE),
    }
    info["pass"] = bool(info["successful"] and not info["unbootable"])
    return info


class ReadOnlyReader:
    """Strictly read-only abstraction over adb root, local device, or offline mock directory."""

    def __init__(self, mode: str, serial: str | None = None, mock_dir: Path | None = None):
        self.mode = mode
        self.serial = serial
        self.mock_dir = mock_dir
        if mode == "mock" and (mock_dir is None or not mock_dir.is_dir()):
            raise PreflightError("--mode mock requires an existing --mock-dir")

    def _adb_base(self) -> list[str]:
        cmd = ["adb"]
        if self.serial:
            cmd += ["-s", self.serial]
        return cmd

    def _mock_path(self, name: str) -> Path:
        assert self.mock_dir is not None
        for cand in (self.mock_dir / f"{name}.img", self.mock_dir / f"{name}.bin", self.mock_dir / name):
            if cand.is_file():
                return cand
        raise PreflightError(f"Mock file not found for {name!r} in {self.mock_dir}")

    def read_head(self, part_name: str, dev_path: str, nbytes: int = 65536) -> bytes:
        if self.mode == "mock":
            p = self._mock_path(part_name)
            with p.open("rb") as f:
                return f.read(nbytes)
        if self.mode == "local":
            with open(dev_path, "rb") as f:
                return f.read(nbytes)
        # adb root read-only dd
        cmd = self._adb_base() + [
            "exec-out",
            f"su -c 'dd if={dev_path} bs=4096 count={(nbytes + 4095) // 4096} status=none'",
        ]
        proc = subprocess.run(cmd, capture_output=True)
        if proc.returncode != 0 or not proc.stdout:
            raise PreflightError(f"adb read_head failed for {part_name} ({dev_path}): {proc.stderr.decode(errors='replace')}")
        return proc.stdout[:nbytes]

    def read_lba_range(self, lun_name: str, dev_path: str, start_lba: int, count_lbas: int) -> bytes:
        nbytes = count_lbas * SECTOR_SIZE
        if self.mode == "mock":
            p = self._mock_path(lun_name)
            with p.open("rb") as f:
                f.seek(start_lba * SECTOR_SIZE)
                data = f.read(nbytes)
            if len(data) != nbytes:
                raise PreflightError(f"Short mock read on {lun_name} at LBA {start_lba} ({len(data)} != {nbytes})")
            return data
        if self.mode == "local":
            fd = os.open(dev_path, os.O_RDONLY)
            try:
                buf = bytearray()
                while len(buf) < nbytes:
                    chunk = os.pread(fd, nbytes - len(buf), start_lba * SECTOR_SIZE + len(buf))
                    if not chunk:
                        raise PreflightError(f"Unexpected EOF reading {dev_path} LBA {start_lba}")
                    buf += chunk
                return bytes(buf)
            finally:
                os.close(fd)
        cmd = self._adb_base() + [
            "exec-out",
            f"su -c 'dd if={dev_path} bs=4096 skip={start_lba} count={count_lbas} status=none'",
        ]
        proc = subprocess.run(cmd, capture_output=True)
        if proc.returncode != 0 or len(proc.stdout) != nbytes:
            raise PreflightError(
                f"adb read_lba_range failed for {dev_path} LBA {start_lba}+{count_lbas}: "
                f"rc={proc.returncode}, got={len(proc.stdout)} B"
            )
        return proc.stdout

    def dump_partition_verified(self, part_name: str, dev_path: str, dest: Path) -> dict:
        """Copy a partition strictly read-only to dest and verify SHA-256 against source."""
        dest.parent.mkdir(parents=True, exist_ok=True)
        if self.mode == "mock":
            src = self._mock_path(part_name)
            src_sha = _sha256_file(src)
            h = hashlib.sha256()
            size = 0
            with src.open("rb") as rf, dest.open("wb") as wf:
                while True:
                    chunk = rf.read(1024 * 1024)
                    if not chunk:
                        break
                    wf.write(chunk)
                    h.update(chunk)
                    size += len(chunk)
            dst_sha = h.hexdigest()
        elif self.mode == "local":
            h_src = hashlib.sha256()
            size = 0
            with open(dev_path, "rb") as rf, dest.open("wb") as wf:
                while True:
                    chunk = rf.read(1024 * 1024)
                    if not chunk:
                        break
                    wf.write(chunk)
                    h_src.update(chunk)
                    size += len(chunk)
            src_sha = h_src.hexdigest()
            dst_sha = _sha256_file(dest)
        else:
            # Compute source SHA-256 on device first, then stream raw bytes via exec-out
            sha_cmd = self._adb_base() + ["shell", f"su -c 'sha256sum {dev_path}'"]
            sha_proc = subprocess.run(sha_cmd, capture_output=True, text=True)
            if sha_proc.returncode != 0 or not sha_proc.stdout.strip():
                raise PreflightError(f"Failed to compute on-device sha256sum for {dev_path}: {sha_proc.stderr}")
            src_sha = sha_proc.stdout.strip().split()[0].lower()

            pull_cmd = self._adb_base() + ["exec-out", f"su -c 'dd if={dev_path} bs=1048576 status=none'"]
            h = hashlib.sha256()
            size = 0
            with subprocess.Popen(pull_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
                assert proc.stdout is not None
                with dest.open("wb") as wf:
                    while True:
                        chunk = proc.stdout.read(1024 * 1024)
                        if not chunk:
                            break
                        wf.write(chunk)
                        h.update(chunk)
                        size += len(chunk)
                _, err = proc.communicate()
                if proc.returncode != 0:
                    raise PreflightError(f"adb pull failed for {part_name}: {err.decode(errors='replace')}")
            dst_sha = h.hexdigest()

        if src_sha != dst_sha:
            raise PreflightError(
                f"SHA-256 verification failed for backup of {part_name}: source={src_sha} != written={dst_sha}"
            )
        return {"partition": part_name, "file": dest.name, "bytes": size, "sha256": dst_sha, "verified": True}


def run_preflight_and_backup(
    reader: ReadOnlyReader,
    backup_dir: Path | None = None,
    skip_backup: bool = False,
) -> dict:
    """Execute all Slot B preflight gates and optional SHA-256 verified golden backup."""
    slot_b_results = {}
    failures = []

    for name, dev_path, kind, expected_magic, desc in SLOT_B_CHECKS:
        try:
            head = reader.read_head(name, dev_path, nbytes=65536)
            if kind == "magic":
                ok = len(head) >= len(expected_magic) and head[:len(expected_magic)] == expected_magic
                detail = f"magic={head[:len(expected_magic)].hex()} expected={expected_magic.hex()} ({desc})"
            elif kind == "nonzero":
                ok = len(head) > 0 and any(b not in (0x00, 0xFF) for b in head)
                detail = f"sampled={len(head)} B non-blank={ok} ({desc})"
            else:
                raise PreflightError(f"Unknown check kind {kind}")
            slot_b_results[name] = {"pass": ok, "detail": detail, "head_sha256": _sha256_bytes(head)}
            if not ok:
                failures.append(f"{name} failed preflight: {detail}")
        except Exception as exc:
            slot_b_results[name] = {"pass": False, "error": str(exc)}
            failures.append(f"{name} read error: {exc}")

    # Verify sda and sde Primary & Backup GPTs
    sda_pri = reader.read_lba_range("sda", "/dev/block/sda", 0, 6)
    sda_hdr = parse_gpt_header(sda_pri[SECTOR_SIZE:2 * SECTOR_SIZE], "sda primary GPT")
    sda_bak_start = sda_hdr["last_usable"] + 1
    sda_bak_count = sda_hdr["backup_lba"] - sda_bak_start + 1
    sda_bak = reader.read_lba_range("sda", "/dev/block/sda", sda_bak_start, sda_bak_count)
    sda_summary, _ = verify_gpt_pair(sda_pri, sda_bak, "sda", SDA_EXPECTED_LAST_LBA)

    sde_pri = reader.read_lba_range("sde", "/dev/block/sde", 0, 6)
    sde_hdr = parse_gpt_header(sde_pri[SECTOR_SIZE:2 * SECTOR_SIZE], "sde primary GPT")
    sde_bak_start = sde_hdr["last_usable"] + 1
    sde_bak_count = sde_hdr["backup_lba"] - sde_bak_start + 1
    sde_bak = reader.read_lba_range("sde", "/dev/block/sde", sde_bak_start, sde_bak_count)
    sde_summary, sde_entries = verify_gpt_pair(sde_pri, sde_bak, "sde", SDE_EXPECTED_LAST_LBA)

    boot_a_status = inspect_boot_a_from_sde_entries(sde_entries, sde_hdr["num_entries"])
    if not boot_a_status["pass"]:
        failures.append(
            f"boot_a is NOT a safe fallback slot (SUCCESSFUL={boot_a_status['successful']}, "
            f"UNBOOTABLE={boot_a_status['unbootable']})"
        )

    preflight_passed = len(failures) == 0
    report = {
        "read_only": True,
        "preflight_passed": preflight_passed,
        "failures": failures,
        "slot_b_checks": slot_b_results,
        "boot_a_status": boot_a_status,
        "gpt_sda": sda_summary,
        "gpt_sde": sde_summary,
        "backups": [],
    }

    if backup_dir is not None and not skip_backup:
        backup_dir.mkdir(parents=True, exist_ok=True)
        gpt_dumps = [
            ("sda_gpt_pri_stock.bin", sda_pri),
            ("sda_gpt_bak_stock.bin", sda_bak),
            ("sde_gpt_pri_stock.bin", sde_pri),
            ("sde_gpt_bak_stock.bin", sde_bak),
        ]
        sha_lines = []
        for fname, blob in gpt_dumps:
            out_p = backup_dir / fname
            out_p.write_bytes(blob)
            rb_sha = _sha256_file(out_p)
            exp_sha = _sha256_bytes(blob)
            if rb_sha != exp_sha:
                raise PreflightError(f"GPT backup readback SHA mismatch for {fname}")
            report["backups"].append({"partition": fname, "file": fname, "bytes": len(blob), "sha256": rb_sha, "verified": True})
            sha_lines.append(f"{rb_sha}  {fname}")

        for part_name in BACKUP_PARTITIONS:
            dev_path = f"/dev/block/by-name/{part_name}"
            dest = backup_dir / f"{part_name}.img"
            info = reader.dump_partition_verified(part_name, dev_path, dest)
            report["backups"].append(info)
            sha_lines.append(f"{info['sha256']}  {info['file']}")

        (backup_dir / "SHA256SUMS.txt").write_text("\n".join(sha_lines) + "\n")
        (backup_dir / "preflight_report.json").write_text(json.dumps(report, indent=2) + "\n")

    return report


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--mode", choices=["adb", "local", "mock"], default="adb",
                   help="Read source: adb (host PC via adb root), local (on-device root), or mock (offline directory)")
    p.add_argument("--serial", default=None, help="Optional ADB device serial")
    p.add_argument("--mock-dir", type=Path, default=None, help="Mock partition directory (when --mode mock)")
    p.add_argument("--backup-dir", type=Path, default=None, help="Directory to store SHA-256 verified golden backups")
    p.add_argument("--skip-backup", action="store_true", help="Run read-only preflight checks only without pulling backups")
    args = p.parse_args()
    try:
        reader = ReadOnlyReader(args.mode, serial=args.serial, mock_dir=args.mock_dir)
        report = run_preflight_and_backup(reader, backup_dir=args.backup_dir, skip_backup=args.skip_backup)
    except PreflightError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    print(json.dumps(report, indent=2))
    if not report["preflight_passed"]:
        print("ABORT: Slot B preflight failed! Do NOT switch to Slot B.", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
