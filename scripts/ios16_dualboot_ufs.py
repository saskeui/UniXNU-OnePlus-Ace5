"""Standalone dual-boot UFS binding helper for OnePlus Ace 5 (giulia / PKG110).

Binds the XNU Vermeer UFS storage driver strictly to LUN 0 sda16 ("ios_root",
32.000 GiB, 4 MiB-aligned at LBAs 52,931,584..61,320,191) and pins the exact
post-repartition CRC32 of sda LBA 0..1.

This keeps Android ColorOS 16 userdata (sda15, LBAs 3,920,350..52,931,583)
physically outside vi_write_allowed() and unreachable from XNU SCSI WRITE(10).

Designed to be called from scripts/prepare-ios16.py with a 3-line hook:
    from ios16_dualboot_ufs import apply_dualboot_ios_root_binding
    apply_dualboot_ios_root_binding(v, block, probe, a.dualboot_ios_root)
"""

from __future__ import annotations

from pathlib import Path
from typing import Dict, Union

DUALBOOT_PARTITION_NAME = "ios_root"
DUALBOOT_TYPE_GUID = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
DUALBOOT_PARTITION_GUID = "A5161050-6975-6C69-6100-556E69584E55"

DUALBOOT_DISK_LAST_LBA = 61321215
DUALBOOT_FIRST_LBA = 52931584
DUALBOOT_LAST_LBA = 61320191
DUALBOOT_PART_BLOCKS = 8388608   # Exact 32.000 GiB in 4 KiB sectors
DUALBOOT_ROOT_BLOCKS = 4194304   # Exact 16.000 GiB RW HFSX window; [16..32 GiB) guard band

ANDROID_USERDATA_FIRST_LBA = 3920350
ANDROID_USERDATA_LAST_LBA = 52931583
ANDROID_USERDATA_BLOCKS = 49011234

# Known non-dualboot CRCs that must never be mistaken for a repartitioned dual-boot GPT
_FORBIDDEN_CRCS = {
    0x45FBEE46: "upstream Redmi K70 (vermeer) stock GPT CRC32",
    0x3CE69154: "un-repartitioned Ace 5 stock single-boot GPT CRC32",
}


def parse_crc32(value: Union[int, str]) -> int:
    """Parse and validate a 32-bit post-repartition sda LBA 0..1 CRC32."""
    if isinstance(value, bool):
        raise ValueError("expected_crc32 must be an integer or hex string, not bool")
    if isinstance(value, int):
        crc = value
    elif isinstance(value, str):
        s = value.strip()
        if s.endswith(("U", "u")):
            s = s[:-1]
        if s.startswith(("0x", "0X")):
            crc = int(s, 16)
        else:
            crc = int(s, 16)
    else:
        raise ValueError(f"Unsupported expected_crc32 type: {type(value).__name__}")

    if crc <= 0 or crc > 0xFFFFFFFF:
        raise ValueError(f"expected_crc32 out of valid uint32 range: 0x{crc:x}")
    if crc in _FORBIDDEN_CRCS:
        raise ValueError(
            f"Refusing expected_crc32=0x{crc:08x} ({_FORBIDDEN_CRCS[crc]}); "
            "pass the post-repartition CRC32 of sda LBA 0..1"
        )
    return crc


def _replace_one_of(path: Path, candidates: tuple[str, ...], replacement: str) -> None:
    """Replace exactly one occurrence of one of the candidate substrings in path."""
    text = path.read_text(errors="surrogateescape")
    if replacement in text and not any(c in text for c in candidates if c != replacement):
        return
    matched = [c for c in candidates if c in text]
    if len(matched) != 1:
        raise RuntimeError(
            f"Source drift in {path.name}: expected exactly one of {candidates!r}, found {matched!r}"
        )
    old = matched[0]
    count = text.count(old)
    if count != 1:
        raise RuntimeError(
            f"Source drift in {path.name}: {old!r} occurred {count} times (expected 1)"
        )
    path.write_text(text.replace(old, replacement, 1), errors="surrogateescape")


def apply_dualboot_ios_root_binding(
    v_dir: Union[str, Path],
    block_path: Union[str, Path],
    probe_path: Union[str, Path],
    expected_crc32: Union[int, str],
) -> Dict[str, Union[str, int]]:
    """Rebind Vermeer/Giulia UFS XNU sources from sda15 (userdata) to sda16 (ios_root).

    Accepts either raw upstream Vermeer sources or sources that have already had
    single-boot Ace 5 constants applied, so prepare-ios16.py can invoke this
    helper cleanly right after its stock Ace 5 edits without source drift.
    """
    crc = parse_crc32(expected_crc32)
    crc_literal = f"0x{crc:08x}U"

    v_path = Path(v_dir)
    gpt_h = v_path / "vermeer_gpt.h"
    policy_h = v_path / "vermeer_media_policy.h"
    blk_c = Path(block_path)
    prb_c = Path(probe_path)

    for required in (gpt_h, policy_h, blk_c, prb_c):
        if not required.is_file():
            raise FileNotFoundError(f"Missing required UFS driver source: {required}")

    # 1. vermeer_gpt.h: bind GPT partition name lookup from "userdata" -> "ios_root"
    _replace_one_of(
        gpt_h,
        ('const char name[] = "userdata";',),
        f'const char name[] = "{DUALBOOT_PARTITION_NAME}";',
    )

    # 2. vermeer_media_policy.h: bind hardware write lock strictly to sda16[0..16 GiB)
    _replace_one_of(
        policy_h,
        ("#define VI_FIRST 2570304ULL", "#define VI_FIRST 3920350ULL"),
        f"#define VI_FIRST {DUALBOOT_FIRST_LBA}ULL",
    )
    _replace_one_of(
        policy_h,
        ("#define VI_PART_BLOCKS 59272123ULL", "#define VI_PART_BLOCKS 57400861ULL"),
        f"#define VI_PART_BLOCKS {DUALBOOT_PART_BLOCKS}ULL",
    )

    # 3. vermeer_ufs_block.c: enforce exact sda16 first LBA & block count and update log string
    _replace_one_of(
        blk_c,
        (
            "g.first != 2570304 || g.blocks != 59272123",
            "g.first != 3920350 || g.blocks != 57400861",
        ),
        f"g.first != {DUALBOOT_FIRST_LBA} || g.blocks != {DUALBOOT_PART_BLOCKS}",
    )
    _replace_one_of(
        blk_c,
        ("userdata first=%llu blocks=%llu",),
        f"{DUALBOOT_PARTITION_NAME} first=%llu blocks=%llu",
    )

    # 4. vermeer_ufs_probe.c: pin Ace 5 disk last LBA and post-repartition sda LBA 0..1 CRC32
    _replace_one_of(
        prb_c,
        (
            "#define EXPECTED_LAST_LBA 61842431U",
            f"#define EXPECTED_LAST_LBA {DUALBOOT_DISK_LAST_LBA}U",
        ),
        f"#define EXPECTED_LAST_LBA {DUALBOOT_DISK_LAST_LBA}U",
    )
    _replace_one_of(
        prb_c,
        (
            "#define EXPECTED_CRC32 0x45fbee46U",
            "#define EXPECTED_CRC32 0x3ce69154U",
        ),
        f"#define EXPECTED_CRC32 {crc_literal}",
    )

    return {
        "mode": "dualboot-ios-root",
        "partition_name": DUALBOOT_PARTITION_NAME,
        "partition_number": 16,
        "disk_last_lba": DUALBOOT_DISK_LAST_LBA,
        "first_lba": DUALBOOT_FIRST_LBA,
        "last_lba": DUALBOOT_LAST_LBA,
        "part_blocks": DUALBOOT_PART_BLOCKS,
        "rw_root_blocks": DUALBOOT_ROOT_BLOCKS,
        "expected_crc32": f"0x{crc:08x}",
        "partition_guid": DUALBOOT_PARTITION_GUID,
        "type_guid": DUALBOOT_TYPE_GUID,
        "android_userdata_excluded_lba_range": [
            ANDROID_USERDATA_FIRST_LBA,
            ANDROID_USERDATA_LAST_LBA,
        ],
    }
