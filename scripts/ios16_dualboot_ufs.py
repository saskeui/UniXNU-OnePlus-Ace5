"""Standalone dual-boot UFS binding helper for OnePlus Ace 5 (giulia / PKG110).

Binds the XNU Vermeer UFS storage driver strictly to LUN 0 sda16 ("ios_root",
32.000 GiB, 4 MiB-aligned at LBAs 52,931,584..61,320,191) and replaces the
brittle sda LBA 0..1 whole-header CRC32 gate in vermeer_ufs_probe.c with
slot-agnostic Ace 5 LUN 0 structural & identity verification:
  - SCSI READ CAPACITY(10): LAST_LOGICAL_BLOCK == 61321215 (0x3a7afff), 4096 B
  - LBA 0 Protective MBR: 0x55AA signature + 0xEE protective partition type
  - LBA 1 Primary GPT Header: "EFI PART" signature, revision 1.0, valid header
    size, zero reserved field, valid GPT Header CRC32 (with [16..20) zeroed),
    current_lba == 1, backup_lba == 61321215
  - LBA 1 Exact Ace 5 Disk GUID at [56..72): 69B78072-23C1-541C-DA56-153BEE235277
    (invariant across Android A/B slot switches that update vbmeta_system_{a,b}
    and vbmeta_vendor_{a,b} GPT entry attributes in sda LBA 2)

This keeps Android ColorOS 16 userdata (sda15, LBAs 3,920,350..52,931,583)
physically outside vi_write_allowed() and unreachable from XNU SCSI WRITE(10),
while allowing ONE single kernel to boot cleanly from both Slot A and Slot B.

Designed to be called from scripts/prepare-ios16.py with:
    from ios16_dualboot_ufs import apply_dualboot_ios_root_binding
    apply_dualboot_ios_root_binding(v, block, probe, a.dualboot_ios_root)
"""

from __future__ import annotations

from pathlib import Path
from typing import Any, Dict, Tuple, Union
import uuid

DUALBOOT_PARTITION_NAME = "ios_root"
DUALBOOT_TYPE_GUID = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
DUALBOOT_PARTITION_GUID = "A5161050-6975-6C69-6100-556E69584E55"
DUALBOOT_DISK_GUID = "69B78072-23C1-541C-DA56-153BEE235277"
DUALBOOT_DISK_GUID_BYTES_LE = uuid.UUID(DUALBOOT_DISK_GUID).bytes_le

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

# Known non-LUN0 / non-disk GUIDs that must never be accepted as LUN 0 Disk GUID
_FORBIDDEN_DISK_GUIDS = {
    "00000000-0000-0000-0000-000000000000": "nil UUID",
    "84F90EE7-763A-6521-E07D-DDAFFB35FCF3": "Ace 5 LUN 4 (sde) Disk GUID, not LUN 0 sda",
    DUALBOOT_PARTITION_GUID: "ios_root partition unique GUID, not LUN 0 Disk GUID",
    DUALBOOT_TYPE_GUID: "Linux filesystem partition type GUID, not LUN 0 Disk GUID",
}

_VERIFIER_BEGIN = "/* GIULIA_DUALBOOT_GPT_VERIFIER_BEGIN */"
_VERIFIER_END = "/* GIULIA_DUALBOOT_GPT_VERIFIER_END */"

_OLD_PROBE_CRC_BLOCK = (
    "    unsigned differences = vermeer_ufs_crc32(DATA, 8192) != EXPECTED_CRC32;\n"
    '    hex(18, "BYTES READ: ", 8192);\n'
    '    hex(19, "CRC CHECK FAILED (0=OK): ", differences);\n'
    '    hex(20, "READ CRC32: ", vermeer_ufs_crc32(DATA, 8192));\n'
    '    hex(21, "ANDROID CRC32: ", EXPECTED_CRC32);\n'
    '    text(23, differences ? "UFS READ: DATA MISMATCH" : "XNU UFS READ: PASS - ANDROID CRC MATCH");\n'
    "    rc = differences ? 13 : 0;\n"
)

_NEW_PROBE_GUID_BLOCK = (
    "    uint32_t read_crc = vermeer_ufs_crc32(DATA, 8192);\n"
    "    uint32_t gpt_hdr_crc = 0, gpt_calc_crc = 0;\n"
    "    int gpt_err = gd_verify_lba01((volatile const uint8_t *)DATA, EXPECTED_LAST_LBA, &gpt_hdr_crc, &gpt_calc_crc);\n"
    '    hex(18, "BYTES READ: ", 8192);\n'
    '    hex(19, "GPT IDENTITY CHECK (0=OK): ", (uint64_t)(unsigned)gpt_err);\n'
    '    hex(20, "READ CRC32: ", read_crc);\n'
    '    hex(21, "GPT HDR CRC32 (STORED/CALC): ", ((uint64_t)gpt_hdr_crc << 32) | gpt_calc_crc);\n'
    '    hex(22, "REFERENCE CRC32 (INFO): ", EXPECTED_CRC32);\n'
    '    text(23, gpt_err ? "UFS READ: DUALBOOT GPT IDENTITY MISMATCH" : "XNU UFS READ: PASS - DUALBOOT DISK GUID MATCH");\n'
    "    rc = gpt_err ? 13 : 0;\n"
)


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
            "pass 'guid' or a post-repartition CRC32 of sda LBA 0..1"
        )
    return crc


def parse_disk_guid(value: str) -> Tuple[str, bytes]:
    """Parse and validate a LUN 0 GPT Disk GUID selector ('guid' or UUID string)."""
    if not isinstance(value, str):
        raise ValueError(f"Disk GUID must be a string, got {type(value).__name__}")
    s = value.strip()
    if not s:
        raise ValueError("Disk GUID selector must not be empty")
    if s.lower() == "guid":
        return DUALBOOT_DISK_GUID, DUALBOOT_DISK_GUID_BYTES_LE
    if s.lower().startswith("guid:"):
        s = s[5:].strip()
    try:
        parsed = uuid.UUID(s)
    except ValueError as exc:
        raise ValueError(f"Invalid LUN 0 Disk GUID {value!r}") from exc
    canonical = str(parsed).upper()
    if canonical in _FORBIDDEN_DISK_GUIDS:
        raise ValueError(
            f"Refusing Disk GUID {canonical} ({_FORBIDDEN_DISK_GUIDS[canonical]})"
        )
    return canonical, parsed.bytes_le


def parse_dualboot_selector(value: Union[int, str]) -> Dict[str, Any]:
    """Parse --dualboot-ios-root selector ('guid', Disk GUID UUID, or hex CRC32).

    Both explicit Disk GUID mode and legacy post-repartition hex CRC32 inputs
    bind vermeer_ufs_probe.c to slot-agnostic Disk GUID + GPT Header CRC32
    verification so Slot A and Slot B boots work with a single XNU kernel.
    """
    if isinstance(value, bool) or value is None:
        raise ValueError("dualboot selector must be 'guid', a Disk GUID UUID, or a hex CRC32")
    if isinstance(value, int):
        crc = parse_crc32(value)
        return {
            "identity_mode": "disk-guid",
            "disk_guid": DUALBOOT_DISK_GUID,
            "disk_guid_bytes_le": DUALBOOT_DISK_GUID_BYTES_LE,
            "reference_crc32": crc,
        }
    if isinstance(value, str):
        s = value.strip()
        if not s:
            raise ValueError("dualboot selector must not be empty")
        if s.lower() == "guid" or s.lower().startswith("guid:") or "-" in s:
            guid_str, guid_bytes = parse_disk_guid(s)
            return {
                "identity_mode": "disk-guid",
                "disk_guid": guid_str,
                "disk_guid_bytes_le": guid_bytes,
                "reference_crc32": None,
            }
        crc = parse_crc32(s)
        return {
            "identity_mode": "disk-guid",
            "disk_guid": DUALBOOT_DISK_GUID,
            "disk_guid_bytes_le": DUALBOOT_DISK_GUID_BYTES_LE,
            "reference_crc32": crc,
        }
    raise ValueError(f"Unsupported dualboot selector type: {type(value).__name__}")


def render_dualboot_gpt_verifier_c(disk_guid_bytes_le: bytes) -> str:
    """Emit self-contained C11 LBA 0..1 Protective MBR + GPT Header + Disk GUID verifier."""
    if not isinstance(disk_guid_bytes_le, (bytes, bytearray)) or len(disk_guid_bytes_le) != 16:
        raise ValueError("disk_guid_bytes_le must be exactly 16 bytes")
    if not any(disk_guid_bytes_le):
        raise ValueError("disk_guid_bytes_le must not be all zeros")
    row0 = ", ".join(f"0x{b:02x}" for b in disk_guid_bytes_le[:8])
    row1 = ", ".join(f"0x{b:02x}" for b in disk_guid_bytes_le[8:])
    return (
        f"{_VERIFIER_BEGIN}\n"
        "static uint32_t gd_le32(volatile const uint8_t *p)\n"
        "{\n"
        "    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |\n"
        "           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);\n"
        "}\n"
        "static uint64_t gd_le64(volatile const uint8_t *p)\n"
        "{\n"
        "    return (uint64_t)gd_le32(p) | ((uint64_t)gd_le32(p + 4) << 32);\n"
        "}\n"
        "static int gd_verify_lba01(volatile const uint8_t *buf, uint64_t expected_last_lba,\n"
        "                           uint32_t *out_hdr_crc, uint32_t *out_calc_crc)\n"
        "{\n"
        "    static const uint8_t expected_disk_guid[16] = {\n"
        f"        {row0},\n"
        f"        {row1}\n"
        "    };\n"
        "    *out_hdr_crc = 0;\n"
        "    *out_calc_crc = 0;\n"
        "    if (buf[510] != 0x55 || buf[511] != 0xaa) return 1;\n"
        "    int has_ee = 0;\n"
        "    for (unsigned p = 0; p < 4; p++) {\n"
        "        if (buf[446 + p * 16 + 4] == 0xee) has_ee = 1;\n"
        "    }\n"
        "    if (!has_ee) return 2;\n"
        "    volatile const uint8_t *h = buf + 4096;\n"
        "    if (gd_le64(h + 0) != 0x5452415020494645ULL) return 3;\n"
        "    if (gd_le32(h + 8) != 0x00010000U) return 4;\n"
        "    uint32_t hdr_size = gd_le32(h + 12);\n"
        "    if (hdr_size < 92U || hdr_size > 4096U) return 5;\n"
        "    if (gd_le32(h + 20) != 0U) return 6;\n"
        "    uint32_t stored_crc = gd_le32(h + 16);\n"
        "    uint32_t crc = ~0U;\n"
        "    for (uint32_t i = 0; i < hdr_size; i++) {\n"
        "        uint8_t b = (i >= 16U && i < 20U) ? 0U : h[i];\n"
        "        crc ^= b;\n"
        "        for (unsigned bit = 0; bit < 8; bit++)\n"
        "            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));\n"
        "    }\n"
        "    crc = ~crc;\n"
        "    *out_hdr_crc = stored_crc;\n"
        "    *out_calc_crc = crc;\n"
        "    if (crc != stored_crc) return 7;\n"
        "    if (gd_le64(h + 24) != 1ULL) return 8;\n"
        "    if (gd_le64(h + 32) != expected_last_lba) return 9;\n"
        "    for (unsigned i = 0; i < 16; i++) {\n"
        "        if (h[56 + i] != expected_disk_guid[i]) return 10;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        f"{_VERIFIER_END}\n"
    )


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


def _inject_probe_verifier(probe_path: Path, verifier_c: str) -> None:
    """Inject (or replace idempotently) gd_verify_lba01 right before vermeer_ufs_probe()."""
    text = probe_path.read_text(errors="surrogateescape")
    if _VERIFIER_BEGIN in text and _VERIFIER_END in text:
        start = text.index(_VERIFIER_BEGIN)
        end = text.index(_VERIFIER_END) + len(_VERIFIER_END)
        if end < len(text) and text[end] == "\n":
            end += 1
        updated = text[:start] + verifier_c + text[end:]
        probe_path.write_text(updated, errors="surrogateescape")
        return
    anchor = "int vermeer_ufs_probe(void)\n"
    count = text.count(anchor)
    if count != 1:
        raise RuntimeError(
            f"Source drift in {probe_path.name}: {anchor!r} occurred {count} times (expected 1)"
        )
    probe_path.write_text(
        text.replace(anchor, verifier_c + "\n" + anchor, 1),
        errors="surrogateescape",
    )


def apply_dualboot_ios_root_binding(
    v_dir: Union[str, Path],
    block_path: Union[str, Path],
    probe_path: Union[str, Path],
    expected_identity: Union[int, str] = "guid",
) -> Dict[str, Any]:
    """Rebind Vermeer/Giulia UFS XNU sources from sda15 (userdata) to sda16 (ios_root).

    Accepts either raw upstream Vermeer sources or sources that have already had
    single-boot Ace 5 constants applied, so prepare-ios16.py can invoke this
    helper cleanly right after its stock Ace 5 edits without source drift.

    expected_identity may be:
      - "guid" (recommended): verifies Ace 5 LUN 0 Disk GUID + GPT Header CRC32
      - an explicit Disk GUID UUID string (e.g. "69B78072-23C1-541C-DA56-153BEE235277")
      - a post-repartition sda LBA 0..1 hex CRC32 (int or "0x..." string): still
        verifies Ace 5 Disk GUID + GPT Header CRC32 across Slot A & Slot B while
        recording the reference CRC32 in EXPECTED_CRC32 for diagnostics.
    """
    sel = parse_dualboot_selector(expected_identity)
    disk_guid: str = sel["disk_guid"]
    disk_guid_bytes_le: bytes = sel["disk_guid_bytes_le"]
    ref_crc: Union[int, None] = sel["reference_crc32"]
    crc_literal = f"0x{ref_crc:08x}U" if ref_crc is not None else "0x00000000U"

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

    # 4. vermeer_ufs_probe.c: pin Ace 5 disk last LBA and verify slot-agnostic Disk GUID + GPT header CRC32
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
    _inject_probe_verifier(prb_c, render_dualboot_gpt_verifier_c(disk_guid_bytes_le))
    _replace_one_of(
        prb_c,
        (_OLD_PROBE_CRC_BLOCK,),
        _NEW_PROBE_GUID_BLOCK,
    )

    return {
        "mode": "dualboot-ios-root",
        "identity_mode": "disk-guid",
        "partition_name": DUALBOOT_PARTITION_NAME,
        "partition_number": 16,
        "disk_guid": disk_guid,
        "disk_guid_bytes_le": disk_guid_bytes_le.hex(),
        "disk_last_lba": DUALBOOT_DISK_LAST_LBA,
        "first_lba": DUALBOOT_FIRST_LBA,
        "last_lba": DUALBOOT_LAST_LBA,
        "part_blocks": DUALBOOT_PART_BLOCKS,
        "rw_root_blocks": DUALBOOT_ROOT_BLOCKS,
        "expected_crc32": f"0x{ref_crc:08x}" if ref_crc is not None else None,
        "partition_guid": DUALBOOT_PARTITION_GUID,
        "type_guid": DUALBOOT_TYPE_GUID,
        "android_userdata_excluded_lba_range": [
            ANDROID_USERDATA_FIRST_LBA,
            ANDROID_USERDATA_LAST_LBA,
        ],
    }
