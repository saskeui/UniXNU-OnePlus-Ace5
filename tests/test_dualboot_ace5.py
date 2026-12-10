#!/usr/bin/env python3
"""Comprehensive offline test suite for OnePlus Ace 5 (giulia / PKG110) lossless dual-boot.

Exercises:
  1. scripts/dualboot/slot_retry_ace5.py (positive arming, primary+backup CRC32,
     exact byte-diff, negative refusals on boot_a/boot_b/LUN-5 sdf)
  2. scripts/dualboot/repartition_sda_ace5.py (exact 61,321,216-sector gpt_sda.txt
     geometry, sda1..14 bit-identical, sda15 3920350..52931583, sda16 52931584..61320191
     exact 32.000 GiB, deterministic CRC32(LBA 0..1), --dry-run, exact --rollback)
  3. scripts/dualboot/preflight_and_backup_ace5.py (Slot B firmware preflight gates,
     negative rejections, SHA-256 verified golden backup)
  4. scripts/pack-payload.py (AVB v1.0 SHA256_RSA4096 AVB0+AVBf footer at 201326592-64,
     signature & payload SHA-256 verification, Android Sparse conversion + simg2img decode)
  5. scripts/ios16_dualboot_ufs.py (XNU UFS driver binding + compiled C ASan/UBSan test
     proving vi_write_allowed permits sda16[0..16G) and blocks ALL of Android sda15,
     and vg_header/vg_userdata resolves ios_root on the repartitioned sda GPT)
"""

from __future__ import annotations

import gzip
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import uuid
import zlib

REPO_ROOT = Path(__file__).resolve().parents[1]
SCRIPTS_DIR = REPO_ROOT / "scripts"
DUALBOOT_DIR = SCRIPTS_DIR / "dualboot"

sys.path.insert(0, str(SCRIPTS_DIR))
sys.path.insert(0, str(DUALBOOT_DIR))

import ios16_dualboot_ufs
import preflight_and_backup_ace5 as preflight_mod
import repartition_sda_ace5 as repart_mod
import slot_retry_ace5 as slot_mod

_pack_spec = importlib.util.spec_from_file_location("pack_payload", SCRIPTS_DIR / "pack-payload.py")
assert _pack_spec is not None and _pack_spec.loader is not None
pack_mod = importlib.util.module_from_spec(_pack_spec)
_pack_spec.loader.exec_module(pack_mod)

SECTOR_SIZE = 4096

# Exact OnePlus Ace 5 (PKG110) stock LUN 0 /dev/block/sda layout from gpt_sda.txt
STOCK_SDA_DISK_GUID = "69B78072-23C1-541C-DA56-153BEE235277"
STOCK_SDA_TOTAL_SECTORS = 61321216
STOCK_SDA_NUM_ENTRIES = 32
STOCK_SDA_PARTITIONS = [
    ("ssd", 6, 7),
    ("persist", 8, 8199),
    ("misc", 8200, 8455),
    ("keystore", 8456, 8583),
    ("frp", 8584, 8711),
    ("vbmeta_system_a", 8712, 8727),
    ("vbmeta_system_b", 8728, 8743),
    ("vbmeta_vendor_a", 8744, 8759),
    ("vbmeta_vendor_b", 8760, 8775),
    ("metadata", 8776, 25159),
    ("rawdump", 25160, 90695),
    ("splash_odm", 90696, 99051),
    ("hybridswap", 99052, 361195),
    ("super", 361196, 3920349),
    ("userdata", 3920350, 61321210),
]

# Exact OnePlus Ace 5 (PKG110) LUN 4 /dev/block/sde geometry from gpt_sde.txt
STOCK_SDE_DISK_GUID = "84F90EE7-763A-6521-E07D-DDAFFB35FCF3"
STOCK_SDE_TOTAL_SECTORS = 1013760
STOCK_SDE_NUM_ENTRIES = 96


def _crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _build_gpt_header(
    current_lba: int,
    backup_lba: int,
    first_usable: int,
    last_usable: int,
    disk_guid_str: str,
    entries_lba: int,
    num_entries: int,
    entries_crc: int,
) -> bytes:
    buf = bytearray(SECTOR_SIZE)
    struct.pack_into(
        "<8sIIIIQQQQ16sQIII",
        buf,
        0,
        b"EFI PART",
        0x00010000,
        92,
        0,
        0,
        current_lba,
        backup_lba,
        first_usable,
        last_usable,
        uuid.UUID(disk_guid_str).bytes_le,
        entries_lba,
        num_entries,
        128,
        entries_crc,
    )
    crc = _crc32(bytes(buf[:92]))
    struct.pack_into("<I", buf, 16, crc)
    return bytes(buf)


def _encode_gpt_entry(type_guid: str, unique_guid: str, first_lba: int, last_lba: int, attrs: int, name: str) -> bytes:
    return (
        uuid.UUID(type_guid).bytes_le
        + uuid.UUID(unique_guid).bytes_le
        + struct.pack("<QQQ", first_lba, last_lba, attrs)
        + name.encode("utf-16le").ljust(72, b"\x00")
    )


def _write_sparse_gpt_disk(
    path: Path,
    total_sectors: int,
    disk_guid_str: str,
    num_entries: int,
    entries_list: list[tuple[int, str, str, int, int, int, str]],
) -> None:
    """Create a sparse 4K-sector disk image with valid Protective MBR + Primary & Backup GPT."""
    last_lba = total_sectors - 1
    first_usable = 6
    last_usable = total_sectors - 6
    entries_bytes = num_entries * 128
    entries_sectors = (entries_bytes + SECTOR_SIZE - 1) // SECTOR_SIZE
    bak_entries_lba = last_lba - entries_sectors

    entries = bytearray(entries_sectors * SECTOR_SIZE)
    for part_idx, type_guid, uniq_guid, first_lba, last_lba_p, attrs, name in entries_list:
        off = part_idx * 128
        entries[off:off + 128] = _encode_gpt_entry(type_guid, uniq_guid, first_lba, last_lba_p, attrs, name)

    entries_crc = _crc32(bytes(entries[:entries_bytes]))
    pri_hdr = _build_gpt_header(1, last_lba, first_usable, last_usable, disk_guid_str, 2, num_entries, entries_crc)
    bak_hdr = _build_gpt_header(last_lba, 1, first_usable, last_usable, disk_guid_str, bak_entries_lba, num_entries, entries_crc)

    # Protective MBR in LBA 0
    mbr = bytearray(SECTOR_SIZE)
    mbr[446 + 4] = 0xEE
    struct.pack_into("<II", mbr, 446 + 8, 1, 0xFFFFFFFF)
    mbr[510:512] = b"\x55\xaa"

    fd = os.open(str(path), os.O_CREAT | os.O_TRUNC | os.O_RDWR, 0o600)
    try:
        os.ftruncate(fd, total_sectors * SECTOR_SIZE)
        os.pwrite(fd, bytes(mbr), 0)
        os.pwrite(fd, pri_hdr, 1 * SECTOR_SIZE)
        os.pwrite(fd, bytes(entries), 2 * SECTOR_SIZE)
        os.pwrite(fd, bytes(entries), bak_entries_lba * SECTOR_SIZE)
        os.pwrite(fd, bak_hdr, last_lba * SECTOR_SIZE)
    finally:
        os.close(fd)


def create_synthetic_sda(path: Path) -> None:
    entries = []
    for idx, (name, first_lba, last_lba) in enumerate(STOCK_SDA_PARTITIONS):
        type_guid = (
            "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"
            if name == "userdata"
            else f"00000000-0000-4000-8000-{idx + 1:012x}"
        )
        uniq_guid = f"11111111-2222-4333-8444-{idx + 1:012x}"
        entries.append((idx, type_guid, uniq_guid, first_lba, last_lba, 0, name))
    _write_sparse_gpt_disk(path, STOCK_SDA_TOTAL_SECTORS, STOCK_SDA_DISK_GUID, STOCK_SDA_NUM_ENTRIES, entries)


def create_synthetic_sde(path: Path, attr_boot_a: int, attr_boot_b: int) -> None:
    # Populate representative Ace 5 LUN 4 entries including boot_a (#13, idx 12) and boot_b (#48, idx 47)
    entries = [
        (0, "A0150000-0000-4000-8000-000000000001", "22222222-0000-4000-8000-000000000001", 6, 1285, 0, "uefi_a"),
        (9, "A0150000-0000-4000-8000-00000000000a", "22222222-0000-4000-8000-00000000000a", 104966, 105221, 0, "abl_a"),
        (12, "20117F86-E985-4357-B9EE-374BC1D8487D", "22222222-0000-4000-8000-00000000000d", 121734, 170885, attr_boot_a, "boot_a"),
        (15, "A0150000-0000-4000-8000-000000000010", "22222222-0000-4000-8000-000000000010", 170938, 170953, 0, "vbmeta_a"),
        (23, "A0150000-0000-4000-8000-000000000018", "22222222-0000-4000-8000-000000000018", 315974, 365125, 0, "vendor_boot_a"),
        (35, "A0150000-0000-4000-8000-000000000024", "22222222-0000-4000-8000-000000000024", 412263, 413542, 0, "uefi_b"),
        (44, "A0150000-0000-4000-8000-00000000002d", "22222222-0000-4000-8000-00000000002d", 517223, 517478, 0, "abl_b"),
        (47, "77036CD4-03D5-42BB-8ED1-37E5A88BAA34", "22222222-0000-4000-8000-000000000030", 533991, 583142, attr_boot_b, "boot_b"),
        (50, "A0150000-0000-4000-8000-000000000033", "22222222-0000-4000-8000-000000000033", 583195, 583210, 0, "vbmeta_b"),
        (58, "A0150000-0000-4000-8000-00000000003b", "22222222-0000-4000-8000-00000000003b", 728231, 777382, 0, "vendor_boot_b"),
    ]
    _write_sparse_gpt_disk(path, STOCK_SDE_TOTAL_SECTORS, STOCK_SDE_DISK_GUID, STOCK_SDE_NUM_ENTRIES, entries)


def _build_minimal_fdt_with_chosen() -> bytes:
    """Build a valid minimal DTB containing root '/' and '/chosen' nodes for fdtput."""
    # FDT tokens
    FDT_BEGIN_NODE = 1
    FDT_END_NODE = 2
    FDT_END = 9
    struct_blk = (
        struct.pack(">I", FDT_BEGIN_NODE) + b"\x00\x00\x00\x00"  # root ""
        + struct.pack(">I", FDT_BEGIN_NODE) + b"chosen\x00\x00"  # "chosen" padded to 4B
        + struct.pack(">I", FDT_END_NODE)
        + struct.pack(">I", FDT_END_NODE)
        + struct.pack(">I", FDT_END)
    )
    mem_rsvmap = b"\x00" * 16
    strings_blk = b""
    hdr_size = 40
    off_mem_rsvmap = hdr_size
    off_dt_struct = off_mem_rsvmap + len(mem_rsvmap)
    off_dt_strings = off_dt_struct + len(struct_blk)
    totalsize = off_dt_strings + len(strings_blk)
    hdr = struct.pack(
        ">IIIIIIIIII",
        0xD00DFEED,
        totalsize,
        off_dt_struct,
        off_dt_strings,
        off_mem_rsvmap,
        17,  # version
        16,  # last_comp_version
        0,   # boot_cpuid_phys
        len(strings_blk),
        len(struct_blk),
    )
    return hdr + mem_rsvmap + struct_blk + strings_blk


def _build_synthetic_fat32_payload(size_bytes: int = 65536) -> bytes:
    """Build a minimal GIULIAESP FAT32 volume accepted by pack-payload.py."""
    assert size_bytes % 512 == 0 and size_bytes >= 4096
    buf = bytearray(size_bytes)
    struct.pack_into("<H", buf, 11, 512)
    struct.pack_into("<I", buf, 32, size_bytes // 512)
    buf[71:82] = b"GIULIAESP  "
    buf[82:90] = b"FAT32   "
    buf[510:512] = b"\x55\xaa"
    # Populate deterministic non-zero data in a couple sectors to test digest & sparse encoding
    buf[4096:4096 + 256] = bytes((i * 37 + 11) & 0xFF for i in range(256))
    return bytes(buf)


def _build_synthetic_firmware_v4() -> bytes:
    """Build a valid Android v4 UEFI boot image accepted by pack-payload.py."""
    dtb = _build_minimal_fdt_with_chosen()
    raw_uefi = b"BOOTSHIM_AND_FD_TEST_IMAGE_" + (b"\x5a" * 8192)
    kernel = gzip.compress(raw_uefi, mtime=0) + dtb
    hdr = bytearray(4096)
    hdr[0:8] = b"ANDROID!"
    struct.pack_into("<I", hdr, 8, len(kernel))
    struct.pack_into("<I", hdr, 12, 0)     # ramdisk_size
    struct.pack_into("<I", hdr, 20, 1584)  # header_size for v4
    struct.pack_into("<I", hdr, 40, 4)     # header_version = 4
    struct.pack_into("<I", hdr, 1580, 0)   # signature_size = 0
    return bytes(hdr) + kernel + b"\x00" * ((-len(kernel)) % 4096)


class TestSlotRetryAce5(unittest.TestCase):
    def test_positive_arm_and_byte_diff_and_crc(self):
        with tempfile.TemporaryDirectory() as td:
            img = Path(td) / "sde_test.img"
            attr_a = slot_mod.ATTR_SUCCESSFUL | (7 << slot_mod.ATTR_TRIES_SHIFT)
            attr_b = slot_mod.ATTR_ACTIVE | (7 << slot_mod.ATTR_TRIES_SHIFT)
            create_synthetic_sde(img, attr_a, attr_b)

            with img.open("rb") as f:
                f.seek(0)
                orig_pri = f.read(6 * SECTOR_SIZE)
                f.seek((STOCK_SDE_TOTAL_SECTORS - 5) * SECTOR_SIZE)
                orig_bak = f.read(5 * SECTOR_SIZE)

            # Dry-run MUST NOT mutate any byte
            dry = slot_mod.inspect_or_arm_slot_b(img, tries=1, dry_run=True)
            self.assertFalse(dry["modified"])
            self.assertEqual(dry["boot_b_before"]["tries"], 7)
            self.assertEqual(dry["boot_b_after"]["tries"], 1)
            with img.open("rb") as f:
                self.assertEqual(f.read(6 * SECTOR_SIZE), orig_pri)

            # Live write on synthetic image
            res = slot_mod.inspect_or_arm_slot_b(img, tries=1, dry_run=False)
            self.assertTrue(res["modified"])
            self.assertTrue(res["readback_verified"])
            self.assertEqual(res["boot_b_after"]["tries"], 1)
            self.assertTrue(res["boot_b_after"]["active"])
            self.assertFalse(res["boot_b_after"]["successful"])
            self.assertFalse(res["boot_b_after"]["unbootable"])

            # Verify exact surgical byte diffs on primary & backup GPT
            b_attr_off = 47 * 128 + 48
            self.assertEqual(res["byte_diffs"]["primary_entries_offsets"], [b_attr_off + 6])
            self.assertEqual(res["byte_diffs"]["backup_entries_offsets"], [b_attr_off + 6])
            self.assertTrue(set(res["byte_diffs"]["primary_header_offsets"]).issubset(set(range(16, 20)) | set(range(88, 92))))
            self.assertTrue(set(res["byte_diffs"]["backup_header_offsets"]).issubset(set(range(16, 20)) | set(range(88, 92))))

            # Re-inspect to confirm primary+backup CRCs and attributes after write
            insp = slot_mod.inspect_or_arm_slot_b(img, inspect_only=True)
            self.assertTrue(insp["boot_a_fallback_safe"])
            self.assertEqual(insp["boot_b_before"]["tries"], 1)
            self.assertTrue(insp["boot_b_before"]["active"])

            # Confirm LBA 0 and non-header/non-boot_b bytes are 100% identical
            with img.open("rb") as f:
                new_pri = f.read(6 * SECTOR_SIZE)
                f.seek((STOCK_SDE_TOTAL_SECTORS - 5) * SECTOR_SIZE)
                new_bak = f.read(5 * SECTOR_SIZE)
            self.assertEqual(new_pri[:SECTOR_SIZE], orig_pri[:SECTOR_SIZE])
            self.assertNotEqual(new_pri, orig_pri)
            self.assertNotEqual(new_bak, orig_bak)

    def test_negative_refusals(self):
        with tempfile.TemporaryDirectory() as td:
            # 1. boot_a NOT successful -> MUST refuse
            img1 = Path(td) / "sde_no_succ.img"
            create_synthetic_sde(
                img1,
                attr_boot_a=7 << slot_mod.ATTR_TRIES_SHIFT,
                attr_boot_b=slot_mod.ATTR_ACTIVE | (7 << slot_mod.ATTR_TRIES_SHIFT),
            )
            with self.assertRaises(slot_mod.SlotRetryError):
                slot_mod.inspect_or_arm_slot_b(img1, tries=1)

            # 2. boot_a UNBOOTABLE -> MUST refuse
            img2 = Path(td) / "sde_a_unbootable.img"
            create_synthetic_sde(
                img2,
                attr_boot_a=slot_mod.ATTR_SUCCESSFUL | slot_mod.ATTR_UNBOOTABLE,
                attr_boot_b=slot_mod.ATTR_ACTIVE | (7 << slot_mod.ATTR_TRIES_SHIFT),
            )
            with self.assertRaises(slot_mod.SlotRetryError):
                slot_mod.inspect_or_arm_slot_b(img2, tries=1)

            # 3. boot_b NOT active -> MUST refuse
            img3 = Path(td) / "sde_b_inactive.img"
            create_synthetic_sde(
                img3,
                attr_boot_a=slot_mod.ATTR_SUCCESSFUL | slot_mod.ATTR_ACTIVE,
                attr_boot_b=7 << slot_mod.ATTR_TRIES_SHIFT,
            )
            with self.assertRaises(slot_mod.SlotRetryError):
                slot_mod.inspect_or_arm_slot_b(img3, tries=1)

            # 4. boot_b tries == 0 -> MUST refuse
            img4 = Path(td) / "sde_b_zero_tries.img"
            create_synthetic_sde(
                img4,
                attr_boot_a=slot_mod.ATTR_SUCCESSFUL,
                attr_boot_b=slot_mod.ATTR_ACTIVE,
            )
            with self.assertRaises(slot_mod.SlotRetryError):
                slot_mod.inspect_or_arm_slot_b(img4, tries=1)

            # 5. Wrong LUN /dev/block/sdf (LUN 5!) -> MUST refuse even with allow_image_file=True!
            fake_sdf = Path(td) / "sdf"
            fake_sdf.write_bytes(b"\x00" * 4096)
            for allow_img in (False, True):
                with self.assertRaises(slot_mod.SlotRetryError) as ctx:
                    slot_mod.validate_device_path("/dev/block/sdf", allow_image_file=allow_img)
                self.assertIn("SAFETY REFUSAL", str(ctx.exception))
                with self.assertRaises(slot_mod.SlotRetryError) as ctx2:
                    slot_mod.validate_device_path(str(fake_sdf), allow_image_file=allow_img)
                self.assertIn("SAFETY REFUSAL", str(ctx2.exception))

            # 6. CLI refusal on /dev/block/sdf exits non-zero
            proc = subprocess.run(
                [sys.executable, str(DUALBOOT_DIR / "slot_retry_ace5.py"), "--device", "/dev/block/sdf"],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("SAFETY REFUSAL", proc.stderr)


class TestRepartitionSdaAce5(unittest.TestCase):
    def test_repartition_dry_run_apply_and_exact_rollback(self):
        with tempfile.TemporaryDirectory() as td:
            img = Path(td) / "sda_ace5.img"
            backup_dir = Path(td) / "gpt_backup"
            create_synthetic_sda(img)

            with img.open("rb") as f:
                orig_pri = f.read(6 * SECTOR_SIZE)
                f.seek((STOCK_SDA_TOTAL_SECTORS - 5) * SECTOR_SIZE)
                orig_bak = f.read(5 * SECTOR_SIZE)
            orig_lba01_crc = _crc32(orig_pri[:2 * SECTOR_SIZE])

            # 1. Dry-run computes deterministic post-repart CRC32 and writes nothing
            dry = repart_mod.repartition_sda(img, dry_run=True)
            self.assertFalse(dry["modified"])
            self.assertTrue(dry["sda1_to_sda14_bit_identical"])
            self.assertEqual(dry["pre_repart_lba0_1_crc32"], f"0x{orig_lba01_crc:08x}")
            self.assertNotEqual(dry["post_repart_lba0_1_crc32"], dry["pre_repart_lba0_1_crc32"])
            with img.open("rb") as f:
                self.assertEqual(f.read(6 * SECTOR_SIZE), orig_pri)

            # 2. Apply repartition with backup
            res = repart_mod.repartition_sda(img, dry_run=False, backup_dir=backup_dir)
            self.assertTrue(res["modified"])
            self.assertTrue(res["readback_verified"])
            self.assertTrue(res["sda1_to_sda14_bit_identical"])
            self.assertEqual(res["post_repart_lba0_1_crc32"], dry["post_repart_lba0_1_crc32"])

            # Verify exact sda15 and sda16 bounds & GUIDs
            s15 = res["sda15_userdata"]
            s16 = res["sda16_ios_root"]
            self.assertEqual((s15["first_lba"], s15["last_lba"], s15["blocks"]), (3920350, 52931583, 49011234))
            self.assertEqual(s15["name"], "userdata")
            self.assertEqual((s16["first_lba"], s16["last_lba"], s16["blocks"]), (52931584, 61320191, 8388608))
            self.assertEqual(s16["blocks"] * SECTOR_SIZE, 32 * 1024 * 1024 * 1024)
            self.assertEqual(s16["first_lba"] % 1024, 0)
            self.assertEqual(s16["name"], "ios_root")
            self.assertEqual(s16["type_guid"], "0FC63DAF-8483-4772-8E79-3D69D8477DE4")
            self.assertEqual(s16["unique_guid"], "A5161050-6975-6C69-6100-556E69584E55")

            # Verify sda1..sda14 raw 128-byte entries are BIT-IDENTICAL and LBA 0..1 CRC matches
            with img.open("rb") as f:
                new_pri = f.read(6 * SECTOR_SIZE)
                f.seek((STOCK_SDA_TOTAL_SECTORS - 5) * SECTOR_SIZE)
                new_bak = f.read(5 * SECTOR_SIZE)
            self.assertEqual(
                new_pri[2 * SECTOR_SIZE:2 * SECTOR_SIZE + 14 * 128],
                orig_pri[2 * SECTOR_SIZE:2 * SECTOR_SIZE + 14 * 128],
            )
            self.assertEqual(f"0x{_crc32(new_pri[:2 * SECTOR_SIZE]):08x}", res["post_repart_lba0_1_crc32"])
            # Primary & Backup GPT both validate cleanly
            preflight_mod.verify_gpt_pair(new_pri, new_bak, "sda", STOCK_SDA_TOTAL_SECTORS - 1)

            # Refusing double-repartition on an already 16-partition dual-boot disk
            with self.assertRaises(repart_mod.RepartitionError):
                repart_mod.repartition_sda(img, dry_run=True)

            # 3. Rollback restores exact original bytes of BOTH primary and backup GPT
            rb = repart_mod.rollback_sda(img, backup_dir=backup_dir, dry_run=False)
            self.assertTrue(rb["modified"])
            self.assertTrue(rb["readback_verified"])
            self.assertEqual(rb["restored_lba0_1_crc32"], f"0x{orig_lba01_crc:08x}")
            with img.open("rb") as f:
                restored_pri = f.read(6 * SECTOR_SIZE)
                f.seek((STOCK_SDA_TOTAL_SECTORS - 5) * SECTOR_SIZE)
                restored_bak = f.read(5 * SECTOR_SIZE)
            self.assertEqual(restored_pri, orig_pri)
            self.assertEqual(restored_bak, orig_bak)

    def test_refuses_protected_luns(self):
        for bad in ("/dev/block/sdf", "/dev/block/sde", "/dev/block/sdb", "/dev/block/sdc"):
            with self.assertRaises(repart_mod.RepartitionError):
                repart_mod.validate_target_path(bad, allow_image_file=True)


class TestPreflightAndBackupAce5(unittest.TestCase):
    def _populate_mock_device(self, mock_dir: Path, boot_a_attr: int | None = None) -> None:
        mock_dir.mkdir(parents=True, exist_ok=True)
        create_synthetic_sda(mock_dir / "sda.img")
        if boot_a_attr is None:
            boot_a_attr = preflight_mod.ATTR_SUCCESSFUL | preflight_mod.ATTR_ACTIVE
        create_synthetic_sde(mock_dir / "sde.img", attr_boot_a=boot_a_attr, attr_boot_b=0)

        magics = {
            "xbl_b": b"\x7fELF" + b"\x02" * 4092,
            "abl_b": b"\x7fELF" + b"\x03" * 4092,
            "tz_b": b"\x7fELF" + b"\x04" * 4092,
            "hyp_b": b"\x7fELF" + b"\x05" * 4092,
            "uefi_b": b"\xaa\x55\x11\x22" + b"\x06" * 4092,
            "vendor_boot_b": b"VNDRBOOT" + b"\x07" * 4088,
            "vbmeta_b": b"AVB0" + b"\x08" * 4092,
            "dtbo_b": b"\xd7\xb7\xab\x1e" + b"\x09" * 4092,
        }
        for name, data in magics.items():
            (mock_dir / f"{name}.img").write_bytes(data)
        for pname in preflight_mod.BACKUP_PARTITIONS:
            p = mock_dir / f"{pname}.img"
            if not p.exists():
                p.write_bytes(f"MOCK_{pname}_DATA".encode().ljust(4096, b"\x11"))

    def test_preflight_pass_and_verified_golden_backup(self):
        with tempfile.TemporaryDirectory() as td:
            mock_dir = Path(td) / "mock"
            backup_dir = Path(td) / "golden"
            self._populate_mock_device(mock_dir)

            reader = preflight_mod.ReadOnlyReader("mock", mock_dir=mock_dir)
            report = preflight_mod.run_preflight_and_backup(reader, backup_dir=backup_dir)
            self.assertTrue(report["read_only"])
            self.assertTrue(report["preflight_passed"])
            self.assertEqual(report["failures"], [])
            self.assertTrue(report["boot_a_status"]["pass"])
            self.assertTrue((backup_dir / "SHA256SUMS.txt").is_file())
            self.assertTrue((backup_dir / "sda_gpt_pri_stock.bin").is_file())
            self.assertTrue((backup_dir / "sda_gpt_bak_stock.bin").is_file())
            self.assertTrue((backup_dir / "sde_gpt_pri_stock.bin").is_file())
            self.assertTrue((backup_dir / "sde_gpt_bak_stock.bin").is_file())
            # 4 GPT dumps + 14 Slot A/B boot partitions = 18 verified files
            self.assertEqual(len(report["backups"]), 4 + len(preflight_mod.BACKUP_PARTITIONS))
            for entry in report["backups"]:
                self.assertTrue(entry["verified"])
                disk_sha = hashlib.sha256((backup_dir / entry["file"]).read_bytes()).hexdigest()
                self.assertEqual(disk_sha, entry["sha256"])

    def test_preflight_fails_on_blank_firmware_or_unsafe_boot_a(self):
        with tempfile.TemporaryDirectory() as td:
            # Blank uefi_b -> FAIL
            m1 = Path(td) / "m1"
            self._populate_mock_device(m1)
            (m1 / "uefi_b.img").write_bytes(b"\x00" * 8192)
            r1 = preflight_mod.run_preflight_and_backup(preflight_mod.ReadOnlyReader("mock", mock_dir=m1), skip_backup=True)
            self.assertFalse(r1["preflight_passed"])
            self.assertFalse(r1["slot_b_checks"]["uefi_b"]["pass"])

            # Bad dtbo_b magic -> FAIL
            m2 = Path(td) / "m2"
            self._populate_mock_device(m2)
            (m2 / "dtbo_b.img").write_bytes(b"\x00\x00\x00\x00" * 1024)
            r2 = preflight_mod.run_preflight_and_backup(preflight_mod.ReadOnlyReader("mock", mock_dir=m2), skip_backup=True)
            self.assertFalse(r2["preflight_passed"])
            self.assertFalse(r2["slot_b_checks"]["dtbo_b"]["pass"])

            # boot_a missing SUCCESSFUL -> FAIL
            m3 = Path(td) / "m3"
            self._populate_mock_device(m3, boot_a_attr=preflight_mod.ATTR_ACTIVE)
            r3 = preflight_mod.run_preflight_and_backup(preflight_mod.ReadOnlyReader("mock", mock_dir=m3), skip_backup=True)
            self.assertFalse(r3["preflight_passed"])
            self.assertFalse(r3["boot_a_status"]["pass"])


@unittest.skipUnless(shutil.which("fdtput"), "fdtput not installed")
class TestPackPayloadAvbAndSparse(unittest.TestCase):
    def _stage_inputs(self, td: Path) -> tuple[Path, Path, Path, Path]:
        fw = _build_synthetic_firmware_v4()
        fw_path = td / "Mu-giulia-0.img"
        fw_path.write_bytes(fw)
        fw_rep = td / "fw-report.json"
        fw_rep.write_text(json.dumps({
            "status": "offline-image-checks-passed",
            "sha256": hashlib.sha256(fw).hexdigest(),
        }))

        payload = _build_synthetic_fat32_payload(65536)
        pl_path = td / "giulia-esp.fat32"
        pl_path.write_bytes(payload)
        pl_rep = td / "pl-report.json"
        pl_rep.write_text(json.dumps({
            "payload_bytes": len(payload),
            "payload_sha256": hashlib.sha256(payload).hexdigest(),
            "purpose": "dualboot unit test",
        }))
        return fw_path, fw_rep, pl_path, pl_rep

    def test_pack_payload_avb_raw_and_sparse_boot_b_192mib(self):
        boot_b_size = 201326592  # Exact 192.0 MiB OnePlus Ace 5 boot_b (/dev/block/sde48)
        with tempfile.TemporaryDirectory() as td_str:
            td = Path(td_str)
            fw_path, fw_rep, pl_path, pl_rep = self._stage_inputs(td)

            # 1. Pack sparse AVB-footered 192 MiB boot_b image via CLI
            sparse_out = td / "boot_b.sparse.img"
            proc = subprocess.run(
                [
                    sys.executable,
                    str(SCRIPTS_DIR / "pack-payload.py"),
                    "--firmware", str(fw_path),
                    "--firmware-report", str(fw_rep),
                    "--payload", str(pl_path),
                    "--payload-report", str(pl_rep),
                    "--header-version", "3",
                    "--avb-partition-bytes", str(boot_b_size),
                    "--avb-partition-name", "boot",
                    "--sparse",
                    "--output", str(sparse_out),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            report = json.loads(sparse_out.with_suffix(".json").read_text())
            self.assertTrue(report["sparse"])
            self.assertEqual(report["header_version"], 3)
            self.assertEqual(report["avb"]["partition_bytes"], boot_b_size)
            self.assertEqual(report["avb"]["partition_name"], "boot")
            self.assertEqual(report["avb"]["algorithm"], "SHA256_RSA4096")

            # Verify sparse file header magic and dramatic size reduction vs 192 MiB raw
            sparse_head = sparse_out.read_bytes()[:28]
            magic, maj, min_, fhdr, chdr, blksz, tot_blks, tot_chunks, _ = struct.unpack("<IHHHHIIII", sparse_head)
            self.assertEqual(magic, 0xED26FF3A)
            self.assertEqual((maj, min_, fhdr, chdr, blksz), (1, 0, 28, 12, 4096))
            self.assertEqual(tot_blks * blksz, boot_b_size)
            self.assertLess(sparse_out.stat().st_size, 2 * 1024 * 1024)

            # Decode sparse image using real simg2img if installed (present on Ubuntu VM)
            simg2img = shutil.which("simg2img")
            self.assertIsNotNone(simg2img, "simg2img is required to validate Android sparse output")
            decoded_raw = td / "boot_b.decoded.raw"
            subprocess.run([simg2img, str(sparse_out), str(decoded_raw)], check=True)
            self.assertEqual(decoded_raw.stat().st_size, boot_b_size)
            raw_bytes = decoded_raw.read_bytes()
            self.assertEqual(hashlib.sha256(raw_bytes).hexdigest(), report["avb"]["raw_partition_sha256"])

            # Verify ANDROID! v3 header, AVB0 at vbmeta_offset, AVBf at 201326592 - 64
            self.assertEqual(raw_bytes[:8], b"ANDROID!")
            self.assertEqual(struct.unpack_from("<I", raw_bytes, 40)[0], 3)
            vb_off = report["avb"]["vbmeta_offset"]
            self.assertEqual(raw_bytes[vb_off:vb_off + 4], b"AVB0")
            self.assertEqual(raw_bytes[boot_b_size - 64:boot_b_size - 60], b"AVBf")

            # Full cryptographic + descriptor verification (same verifier validated on stock boot_a.img!)
            verified = pack_mod.verify_avb_hash_footer(raw_bytes, expected_partition_name="boot")
            self.assertEqual(verified["algorithm"], "SHA256_RSA4096")
            self.assertEqual(verified["hash_descriptor"]["digest"], report["avb"]["digest"])
            self.assertEqual(verified["properties"]["com.android.build.boot.os_version"], "14")
            self.assertEqual(verified["properties"]["com.android.build.boot.security_patch"], "2025-12-01")

            # Tamper check 1: corrupt 1 byte of boot image -> MUST fail digest check
            bad_payload = bytearray(raw_bytes)
            bad_payload[4096] ^= 0x01
            with self.assertRaises(ValueError):
                pack_mod.verify_avb_hash_footer(bytes(bad_payload), expected_partition_name="boot")

            # Tamper check 2: corrupt 1 byte of RSA-4096 signature -> MUST fail signature check
            bad_sig = bytearray(raw_bytes)
            bad_sig[vb_off + 256 + 32] ^= 0x80
            with self.assertRaises(ValueError):
                pack_mod.verify_avb_hash_footer(bytes(bad_sig), expected_partition_name="boot")

            # 3. Raw (non-sparse) AVB-footered 192 MiB boot_b image with explicit RSA-4096 key
            pem_path = td / "dev_avb_rsa4096.pem"
            subprocess.run(
                ["openssl", "genrsa", "-out", str(pem_path), "4096"],
                check=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            raw_avb_out = td / "boot_b.raw.img"
            proc3 = subprocess.run(
                [
                    sys.executable,
                    str(SCRIPTS_DIR / "pack-payload.py"),
                    "--firmware", str(fw_path),
                    "--firmware-report", str(fw_rep),
                    "--payload", str(pl_path),
                    "--payload-report", str(pl_rep),
                    "--header-version", "3",
                    "--avb-partition-bytes", str(boot_b_size),
                    "--avb-partition-name", "boot",
                    "--avb-key", str(pem_path),
                    "--output", str(raw_avb_out),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc3.returncode, 0, msg=proc3.stderr)
            raw_avb_rep = json.loads(raw_avb_out.with_suffix(".json").read_text())
            self.assertEqual(raw_avb_out.stat().st_size, boot_b_size)
            self.assertEqual(raw_avb_rep["sha256"], raw_avb_rep["avb"]["raw_partition_sha256"])
            self.assertNotIn("sparse", raw_avb_rep)
            verified_raw = pack_mod.verify_avb_hash_footer(raw_avb_out.read_bytes(), expected_partition_name="boot")
            self.assertEqual(verified_raw["public_key_sha256"], raw_avb_rep["avb"]["public_key_sha256"])

            # 2. Pack non-AVB legacy raw image -> verify 100% backward compatibility
            legacy_out = td / "boot_legacy.img"
            proc2 = subprocess.run(
                [
                    sys.executable,
                    str(SCRIPTS_DIR / "pack-payload.py"),
                    "--firmware", str(fw_path),
                    "--firmware-report", str(fw_rep),
                    "--payload", str(pl_path),
                    "--payload-report", str(pl_rep),
                    "--header-version", "3",
                    "--output", str(legacy_out),
                ],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc2.returncode, 0, msg=proc2.stderr)
            legacy_rep = json.loads(legacy_out.with_suffix(".json").read_text())
            self.assertNotIn("avb", legacy_rep)
            self.assertNotIn("sparse", legacy_rep)
            self.assertEqual(legacy_out.read_bytes(), raw_bytes[:report["raw_boot_bytes"]])


class TestIos16DualbootUfsBindingAndCWriteLock(unittest.TestCase):
    def _stage_vermeer_sources(self, dst_dir: Path) -> None:
        ref = Path("/home/lzy/ace5-ios16/reference/xnu/vermeer")
        if ref.is_dir():
            for fname in ("vermeer_gpt.h", "vermeer_media_policy.h", "vermeer_ufs_block.c", "vermeer_ufs_probe.c"):
                shutil.copyfile(ref / fname, dst_dir / fname)
            return
        raise unittest.SkipTest("Pinned reference /home/lzy/ace5-ios16/reference/xnu/vermeer not present")

    def test_binding_and_compiled_c_write_lock_and_gpt_parser(self):
        gcc = shutil.which("gcc") or shutil.which("clang")
        self.assertIsNotNone(gcc, "gcc or clang is required to compile C write-lock verification test")

        with tempfile.TemporaryDirectory() as td_str:
            td = Path(td_str)

            # First build and repartition a synthetic Ace 5 sda image to get a real post-repart GPT & CRC32
            sda_img = td / "sda.img"
            create_synthetic_sda(sda_img)
            repart_res = repart_mod.repartition_sda(sda_img, dry_run=False)
            post_crc = repart_res["post_repart_lba0_1_crc32"]
            gpt_dump = td / "sda_dualboot_pri.bin"
            with sda_img.open("rb") as f:
                gpt_dump.write_bytes(f.read(6 * SECTOR_SIZE))

            # Reject stock CRCs (K70 and Ace 5 single-boot)
            for forbidden in ("0x45fbee46U", "0x3ce69154U", "0x0", 0):
                with self.assertRaises(ValueError):
                    ios16_dualboot_ufs.parse_crc32(forbidden)

            # Test binding on BOTH raw upstream Vermeer sources AND pre-patched single-boot Ace 5 sources
            # across BOTH explicit "guid" selector and legacy post-repartition hex CRC32 input.
            for mode in ("upstream_vermeer", "ace5_singleboot"):
                for sel_tag, sel_val in (("crc", post_crc), ("guid", "guid")):
                    v_dir = td / f"{mode}_{sel_tag}"
                    v_dir.mkdir()
                    self._stage_vermeer_sources(v_dir)
                    blk = v_dir / "vermeer_ufs_block.c"
                    prb = v_dir / "vermeer_ufs_probe.c"
                    pol = v_dir / "vermeer_media_policy.h"

                    if mode == "ace5_singleboot":
                        prb.write_text(prb.read_text().replace("61842431U", "61321215U").replace("0x45fbee46U", "0x3ce69154U"))
                        pol.write_text(pol.read_text().replace("2570304ULL", "3920350ULL").replace("59272123ULL", "57400861ULL"))
                        blk.write_text(blk.read_text().replace("g.first != 2570304 || g.blocks != 59272123", "g.first != 3920350 || g.blocks != 57400861"))

                    meta = ios16_dualboot_ufs.apply_dualboot_ios_root_binding(v_dir, blk, prb, sel_val)
                    self.assertEqual(meta["partition_name"], "ios_root")
                    self.assertEqual(meta["identity_mode"], "disk-guid")
                    self.assertEqual(meta["disk_guid"], STOCK_SDA_DISK_GUID)
                    self.assertEqual(meta["first_lba"], 52931584)
                    self.assertEqual(meta["part_blocks"], 8388608)
                    expected_crc_meta = post_crc if sel_tag == "crc" else None
                    expected_crc_macro = f"{post_crc}U" if sel_tag == "crc" else "0x00000000U"
                    self.assertEqual(meta["expected_crc32"], expected_crc_meta)
                    prb_text = prb.read_text()
                    self.assertIn(f"#define EXPECTED_CRC32 {expected_crc_macro}", prb_text)
                    self.assertIn("#define EXPECTED_LAST_LBA 61321215U", prb_text)
                    self.assertIn("gd_verify_lba01", prb_text)
                    self.assertIn("XNU UFS READ: PASS - DUALBOOT DISK GUID MATCH", prb_text)
                    self.assertIn("g.first != 52931584 || g.blocks != 8388608", blk.read_text())
                    self.assertIn("ios_root first=%llu blocks=%llu", blk.read_text())

            # Compile and run a C verification test with ASan + UBSan against the bound headers!
            v_bound = td / "ace5_singleboot_guid"
            c_test = td / "test_dualboot_lock.c"
            c_bin = td / "test_dualboot_lock"
            c_test.write_text(
                """
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define VERMEER_HOST_TEST 1
#include "vermeer_gpt.h"
#include "vermeer_media_policy.h"

int main(int argc, char **argv) {
    assert(argc == 2);

    /* 1. Verify vi_write_allowed PERMITS sda16[0..16 GiB) */
    assert(vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL, 1));
    assert(vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL, 2));
    assert(vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL + 4194304ULL - 2, 2));
    assert(vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL + 4194304ULL - 1, 1));

    /* 2. Verify vi_write_allowed BLOCKS ALL of Android sda15 userdata (3920350..52931583)! */
    assert(!vi_write_allowed(1, 3920350ULL, 57400861ULL, 3920350ULL, 1));
    assert(!vi_write_allowed(1, 3920350ULL, 49011234ULL, 3920350ULL, 1));
    assert(!vi_write_allowed(1, 3920350ULL, 49011234ULL, 52931583ULL, 1));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 3920350ULL, 1));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931583ULL, 1));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931583ULL, 2));

    /* Sweep sample LBAs across sda1..sda15: every single one MUST be denied */
    for (uint64_t lba = 0; lba < 52931584ULL; lba += 131071ULL) {
        assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, lba, 1));
        assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, lba, 2));
    }

    /* 3. Verify 16..32 GiB guard band, crossing boundary, count=0/3, and enabled=0 are BLOCKED */
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL + 4194304ULL - 1, 2));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL + 4194304ULL, 1));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 61320191ULL, 1));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL, 0));
    assert(!vi_write_allowed(1, 52931584ULL, 8388608ULL, 52931584ULL, 3));
    assert(!vi_write_allowed(0, 52931584ULL, 8388608ULL, 52931584ULL, 1));

    /* 4. Verify vermeer_gpt.h parses the repartitioned sda GPT and binds strictly to ios_root */
    uint8_t data[24576];
    FILE *f = fopen(argv[1], "rb");
    assert(f != NULL);
    assert(fread(data, 1, sizeof(data), f) == sizeof(data));
    fclose(f);
    struct vermeer_gpt g;
    assert(vg_header(data + 4096, 61321215ULL, &g) == 0);
    assert(g.entries_bytes == 4096 && g.entries_lba == 2);
    assert(vg_userdata(data + 8192, &g) == 0);
    assert(g.first == 52931584ULL && g.blocks == 8388608ULL);

    /* Tamper 1 bit in GPT entries -> MUST fail CRC check */
    data[8192 + 4095] ^= 1;
    assert(vg_userdata(data + 8192, &g) != 0);

    printf("C_WRITE_LOCK_AND_GPT_PASS\\n");
    return 0;
}
"""
            )
            subprocess.run(
                [
                    gcc,
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-fsanitize=address,undefined",
                    f"-I{v_bound}",
                    str(c_test),
                    "-o",
                    str(c_bin),
                ],
                check=True,
            )
            run = subprocess.run([str(c_bin), str(gpt_dump)], capture_output=True, text=True, check=True)
            self.assertIn("C_WRITE_LOCK_AND_GPT_PASS", run.stdout)

    def test_dualboot_disk_guid_selector_and_compiled_c_verifier(self):
        """Verify Disk GUID + GPT header CRC32 invariants across Slot A & Slot B without needing reference checkout."""
        gcc = shutil.which("gcc") or shutil.which("clang")
        self.assertIsNotNone(gcc, "gcc or clang is required to compile C Disk GUID verification test")

        # 1. Selector validation (positive & negative)
        sel_guid = ios16_dualboot_ufs.parse_dualboot_selector("guid")
        self.assertEqual(sel_guid["identity_mode"], "disk-guid")
        self.assertEqual(sel_guid["disk_guid"], STOCK_SDA_DISK_GUID)
        self.assertEqual(
            sel_guid["disk_guid_bytes_le"],
            bytes.fromhex("7280b769c1231c54da56153bee235277"),
        )
        self.assertIsNone(sel_guid["reference_crc32"])

        sel_uuid = ios16_dualboot_ufs.parse_dualboot_selector(f"guid:{STOCK_SDA_DISK_GUID.lower()}")
        self.assertEqual(sel_uuid["disk_guid"], STOCK_SDA_DISK_GUID)
        self.assertIsNone(sel_uuid["reference_crc32"])

        sel_crc = ios16_dualboot_ufs.parse_dualboot_selector("0xd1a8b0c6")
        self.assertEqual(sel_crc["identity_mode"], "disk-guid")
        self.assertEqual(sel_crc["disk_guid"], STOCK_SDA_DISK_GUID)
        self.assertEqual(sel_crc["reference_crc32"], 0xD1A8B0C6)

        for bad in (
            "",
            "   ",
            True,
            False,
            None,
            0,
            "0x45fbee46U",
            "0x3ce69154U",
            "00000000-0000-0000-0000-000000000000",
            STOCK_SDE_DISK_GUID,
            ios16_dualboot_ufs.DUALBOOT_PARTITION_GUID,
            ios16_dualboot_ufs.DUALBOOT_TYPE_GUID,
            "not-a-guid-or-crc",
        ):
            with self.assertRaises(ValueError, msg=f"Should reject {bad!r}"):
                ios16_dualboot_ufs.parse_dualboot_selector(bad)

        # 2. Patch minimal representative Vermeer UFS files and extract verbatim emitted C verifier
        with tempfile.TemporaryDirectory() as td_str:
            td = Path(td_str)
            v_dir = td / "vermeer"
            v_dir.mkdir()
            (v_dir / "vermeer_gpt.h").write_text('const char name[] = "userdata";\n')
            (v_dir / "vermeer_media_policy.h").write_text(
                "#define VI_FIRST 3920350ULL\n#define VI_PART_BLOCKS 57400861ULL\n"
            )
            (v_dir / "vermeer_ufs_block.c").write_text(
                'if (!error && (g.first != 3920350 || g.blocks != 57400861)) error = ENXIO;\n'
                'printf("VERMEER BLOCK: GPT CRC/bounds verified; userdata first=%llu blocks=%llu\\n", vb.first, vb.blocks);\n'
            )
            prb = v_dir / "vermeer_ufs_probe.c"
            prb.write_text(
                "#define EXPECTED_LAST_LBA 61321215U\n"
                "#define EXPECTED_CRC32 0x3ce69154U\n"
                "int vermeer_ufs_probe(void)\n"
                "{\n"
                "    unsigned differences = vermeer_ufs_crc32(DATA, 8192) != EXPECTED_CRC32;\n"
                '    hex(18, "BYTES READ: ", 8192);\n'
                '    hex(19, "CRC CHECK FAILED (0=OK): ", differences);\n'
                '    hex(20, "READ CRC32: ", vermeer_ufs_crc32(DATA, 8192));\n'
                '    hex(21, "ANDROID CRC32: ", EXPECTED_CRC32);\n'
                '    text(23, differences ? "UFS READ: DATA MISMATCH" : "XNU UFS READ: PASS - ANDROID CRC MATCH");\n'
                "    rc = differences ? 13 : 0;\n"
                "    return rc;\n"
                "}\n"
            )

            meta = ios16_dualboot_ufs.apply_dualboot_ios_root_binding(
                v_dir, v_dir / "vermeer_ufs_block.c", prb, "guid"
            )
            self.assertEqual(meta["identity_mode"], "disk-guid")
            self.assertEqual(meta["disk_guid"], STOCK_SDA_DISK_GUID)
            self.assertEqual(meta["disk_guid_bytes_le"], "7280b769c1231c54da56153bee235277")
            self.assertIsNone(meta["expected_crc32"])

            # Idempotent second invocation must succeed without source drift
            meta2 = ios16_dualboot_ufs.apply_dualboot_ios_root_binding(
                v_dir, v_dir / "vermeer_ufs_block.c", prb, "guid"
            )
            self.assertEqual(meta2, meta)

            prb_text = prb.read_text()
            self.assertIn("#define EXPECTED_CRC32 0x00000000U", prb_text)
            self.assertIn("XNU UFS READ: PASS - DUALBOOT DISK GUID MATCH", prb_text)
            begin_marker = ios16_dualboot_ufs._VERIFIER_BEGIN
            end_marker = ios16_dualboot_ufs._VERIFIER_END
            verifier_src = prb_text[prb_text.index(begin_marker):prb_text.index(end_marker) + len(end_marker)]

            # 3. Build Slot A active and Slot B active LBA 0..1 images in memory (cross-platform, no os.pwrite)
            mbr = bytearray(SECTOR_SIZE)
            mbr[446 + 4] = 0xEE
            struct.pack_into("<II", mbr, 446 + 8, 1, 0xFFFFFFFF)
            mbr[510:512] = b"\x55\xaa"

            def _make_lba01(entries_crc: int, *, disk_guid: str = STOCK_SDA_DISK_GUID,
                            current_lba: int = 1, backup_lba: int = 61321215) -> bytes:
                hdr = _build_gpt_header(
                    current_lba, backup_lba, 6, 61321210, disk_guid, 2, STOCK_SDA_NUM_ENTRIES, entries_crc
                )
                return bytes(mbr) + hdr

            slot_a_lba01 = _make_lba01(0x83328FAC)
            slot_b_lba01 = _make_lba01(0x12345678)
            self.assertNotEqual(_crc32(slot_a_lba01), _crc32(slot_b_lba01))

            slot_a_path = td / "slot_a.bin"
            slot_b_path = td / "slot_b.bin"
            slot_a_path.write_bytes(slot_a_lba01)
            slot_b_path.write_bytes(slot_b_lba01)

            c_src = td / "test_gd_verify.c"
            c_bin = td / ("test_gd_verify.exe" if os.name == "nt" else "test_gd_verify")
            c_src.write_text(
                "#include <assert.h>\n"
                "#include <stdint.h>\n"
                "#include <stdio.h>\n"
                "#include <string.h>\n"
                + verifier_src
                + "\n"
                "static void recompute_hdr_crc(uint8_t *h) {\n"
                "    uint32_t sz = gd_le32(h + 12);\n"
                "    h[16] = h[17] = h[18] = h[19] = 0;\n"
                "    uint32_t crc = ~0U;\n"
                "    for (uint32_t i = 0; i < sz; i++) {\n"
                "        crc ^= h[i];\n"
                "        for (unsigned bit = 0; bit < 8; bit++)\n"
                "            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));\n"
                "    }\n"
                "    crc = ~crc;\n"
                "    h[16] = (uint8_t)(crc & 0xffU);\n"
                "    h[17] = (uint8_t)((crc >> 8) & 0xffU);\n"
                "    h[18] = (uint8_t)((crc >> 16) & 0xffU);\n"
                "    h[19] = (uint8_t)((crc >> 24) & 0xffU);\n"
                "}\n"
                "static void load_8k(const char *path, uint8_t out[8192]) {\n"
                '    FILE *f = fopen(path, "rb");\n'
                "    assert(f != NULL);\n"
                "    assert(fread(out, 1, 8192, f) == 8192);\n"
                "    fclose(f);\n"
                "}\n"
                "int main(int argc, char **argv) {\n"
                "    assert(argc == 3);\n"
                "    uint8_t a[8192], b[8192], bad[8192];\n"
                "    uint32_t stored = 0, calc = 0;\n"
                "    load_8k(argv[1], a);\n"
                "    load_8k(argv[2], b);\n"
                "    /* Both Slot A and Slot B LBA 0..1 MUST pass with identical kernel verifier */\n"
                "    assert(gd_verify_lba01(a, 61321215ULL, &stored, &calc) == 0 && stored == calc);\n"
                "    assert(gd_verify_lba01(b, 61321215ULL, &stored, &calc) == 0 && stored == calc);\n"
                "    /* 1. Missing PMBR 0x55AA -> rc=1 */\n"
                "    memcpy(bad, a, 8192); bad[510] = 0;\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 1);\n"
                "    /* 2. Missing PMBR 0xEE -> rc=2 */\n"
                "    memcpy(bad, a, 8192); bad[450] = 0x83;\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 2);\n"
                "    /* 3. Bad EFI PART signature -> rc=3 */\n"
                "    memcpy(bad, a, 8192); bad[4096] = 'X';\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 3);\n"
                "    /* 4. Bad revision -> rc=4 */\n"
                "    memcpy(bad, a, 8192); bad[4096 + 8] = 1;\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 4);\n"
                "    /* 5. Bad hdr_size -> rc=5 */\n"
                "    memcpy(bad, a, 8192); bad[4096 + 12] = 91;\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 5);\n"
                "    /* 6. Non-zero reserved -> rc=6 */\n"
                "    memcpy(bad, a, 8192); bad[4096 + 20] = 1;\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 6);\n"
                "    /* 7. Corrupted GPT header CRC32 -> rc=7 */\n"
                "    memcpy(bad, a, 8192); bad[4096 + 88] ^= 1;\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 7 && stored != calc);\n"
                "    /* 8. Wrong current_lba (with recomputed CRC) -> rc=8 */\n"
                "    memcpy(bad, a, 8192); bad[4096 + 24] = 2; recompute_hdr_crc(bad + 4096);\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 8);\n"
                "    /* 9. Wrong backup_lba (K70 61842431, with recomputed CRC) -> rc=9 */\n"
                "    memcpy(bad, a, 8192);\n"
                "    uint64_t k70_last = 61842431ULL;\n"
                "    for (unsigned i = 0; i < 8; i++) bad[4096 + 32 + i] = (uint8_t)(k70_last >> (8 * i));\n"
                "    recompute_hdr_crc(bad + 4096);\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 9);\n"
                "    /* 10. Wrong Disk GUID (1 bit flipped, with recomputed CRC) -> rc=10 */\n"
                "    memcpy(bad, a, 8192); bad[4096 + 56] ^= 0x01; recompute_hdr_crc(bad + 4096);\n"
                "    assert(gd_verify_lba01(bad, 61321215ULL, &stored, &calc) == 10);\n"
                '    printf("C_DISK_GUID_SLOT_AB_PASS\\n");\n'
                "    return 0;\n"
                "}\n"
            )
            cmd = [gcc, "-std=c11", "-Wall", "-Wextra", "-Werror"]
            if os.name != "nt":
                cmd.append("-fsanitize=address,undefined")
            cmd += [str(c_src), "-o", str(c_bin)]
            subprocess.run(cmd, check=True)
            run = subprocess.run([str(c_bin), str(slot_a_path), str(slot_b_path)], capture_output=True, text=True, check=True)
            self.assertIn("C_DISK_GUID_SLOT_AB_PASS", run.stdout)


class TestGiuliaInitrdDxeSourceContract(unittest.TestCase):
    def test_unaligned_scan_and_backward_compat_present(self):
        src = (
            REPO_ROOT
            / "uefi-overlay/Platforms/OnePlus/giuliaPkg/Drivers/GiuliaInitrdDxe/GiuliaInitrdDxe.c"
        ).read_text()
        self.assertIn("IsReadableRamRange (", src)
        self.assertIn("ScanInitrdUnaligned (", src)
        self.assertIn("ScanInitrdUnaligned (Start, End, 8)", src)
        self.assertIn("AllocatePages (AllocateAnyPages, EfiBootServicesData", src)
        # Ensure all fastboot boot backward-compat fallbacks remain intact
        self.assertIn("for (Pass = 0; Pass < 2; Pass++)", src)
        self.assertIn("return ScanBootRam ();", src)


if __name__ == "__main__":
    unittest.main(verbosity=2)
