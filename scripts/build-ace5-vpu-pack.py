#!/usr/bin/env python3
"""Build and verify a deterministic SM8650 Iris VPU v3.3 PAS 9 firmware pack (GVFWPK1).

Parses the stock OnePlus Ace 5 (giulia / PKG110, SM8650) signed Iris VPU v3.3
firmware (`vpu33_4v.mbn`), validates its ELF32 Xtensa layout, Qualcomm hash
segment, PF_RELOCATABLE PT_LOAD segments, and `video_region@9bb00000` (8 MiB)
carveout fit, and writes a deterministic 4 KiB-aligned `GVFWPK1` container
suitable for `ios16/media/giulia_iris_vpu_pas.h` and `embed-vpu-firmware.py`.

Vendor firmware bytes never enter source control. The input `.mbn` is opened
strictly read-only.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

MAGIC = b'GVFWPK1\0'
FORMAT_VERSION = 1
PAGE = 4096
HEADER_BYTES = PAGE
SEG_TABLE_OFFSET = 192
SEG_RECORD_BYTES = 32
MAX_SEGMENTS = 64
MAX_PACK_BYTES = 16 * 1024 * 1024

PAS_ID_IRIS_VPU = 9
CARVEOUT_PHYS = 0x9BB00000
CARVEOUT_BYTES = 0x00800000
EXPECTED_ELF_MACHINE = 0x5E  # EM_XTENSA
PF_QCOM_TYPE_MASK = 0x07000000
PF_QCOM_HASH = 0x02000000
PF_QCOM_RELOCATABLE = 0x08000000
PACK_FLAG_RELOCATABLE = 0x00000001

# Known verified stock OnePlus Ace 5 (PKG110) vpu33_4v.mbn reference metadata.
STOCK_VPU33_SHA256 = '74cd87bfc979b0db0a2a8b85c3cc525505ad9793115a267afb0c3aa1594816f9'
STOCK_VPU33_BYTES = 2339528

ELF32 = struct.Struct('<16sHHIIIIIHHHHHH')
PHDR32 = struct.Struct('<IIIIIIII')
PACK_HDR_PREFIX = struct.Struct('<8sIIIIQ12I')
assert PACK_HDR_PREFIX.size == 80
SEG_REC = struct.Struct('<8I')


def _align_up(value: int, align: int = PAGE) -> int:
    return (value + align - 1) & ~(align - 1)


def parse_vpu_mbn(data: bytes) -> dict:
    """Strictly parse and validate an SM8650 Iris VPU v3.3 signed ELF32 .mbn."""
    if len(data) < ELF32.size or len(data) > MAX_PACK_BYTES:
        raise ValueError(f'Invalid vpu33_4v.mbn length: {len(data)}')

    (
        e_ident,
        e_type,
        e_machine,
        e_version,
        e_entry,
        e_phoff,
        _e_shoff,
        _e_flags,
        e_ehsize,
        e_phentsize,
        e_phnum,
        _e_shentsize,
        _e_shnum,
        _e_shstrndx,
    ) = ELF32.unpack_from(data, 0)

    if e_ident[:7] != b'\x7fELF\x01\x01\x01':
        raise ValueError('Expected 32-bit little-endian ELF1 container')
    if e_type != 2:
        raise ValueError(f'Expected ET_EXEC (2), got {e_type}')
    if e_machine != EXPECTED_ELF_MACHINE:
        raise ValueError(f'Expected EM_XTENSA (0x{EXPECTED_ELF_MACHINE:x}), got 0x{e_machine:x}')
    if e_version != 1 or e_ehsize != ELF32.size or e_phentsize != PHDR32.size or e_phoff != ELF32.size:
        raise ValueError('Unsupported ELF32 header geometry')
    if not (3 <= e_phnum <= MAX_SEGMENTS + 16):
        raise ValueError(f'Unsupported program header count: {e_phnum}')

    header_bytes = ELF32.size + e_phnum * PHDR32.size
    if header_bytes > len(data):
        raise ValueError('Truncated ELF32 program header table')

    phdrs = [PHDR32.unpack_from(data, e_phoff + i * PHDR32.size) for i in range(e_phnum)]

    # PH[0]: Qualcomm ELF header + program header table descriptor
    ph0 = phdrs[0]
    if ph0[0] != 0 or ph0[1] != 0 or ph0[4] != header_bytes or ph0[5] != 0:
        raise ValueError('Invalid Qualcomm PAS PH[0] header segment')

    hash_entries = []
    load_segments = []
    empty_load_indices = []
    lowest_pa = None
    highest_end = 0

    for idx in range(1, e_phnum):
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = phdrs[idx]
        if (p_flags & PF_QCOM_TYPE_MASK) == PF_QCOM_HASH:
            if p_type != 0 or p_filesz == 0 or p_filesz != p_memsz:
                raise ValueError(f'Invalid Qualcomm hash segment at PH[{idx}]')
            if p_offset > len(data) or p_filesz > len(data) - p_offset:
                raise ValueError(f'Hash segment PH[{idx}] out of file bounds')
            hash_entries.append((idx, p_offset, p_filesz))
            continue

        if p_type != 1:
            raise ValueError(f'Unexpected non-PT_LOAD segment PH[{idx}] type={p_type}')
        if not (p_flags & PF_QCOM_RELOCATABLE):
            raise ValueError(f'PT_LOAD PH[{idx}] missing PF_RELOCATABLE (0x08000000)')
        if p_filesz > p_memsz:
            raise ValueError(f'PT_LOAD PH[{idx}] filesz ({p_filesz}) > memsz ({p_memsz})')
        if p_align and (p_align & (p_align - 1)):
            raise ValueError(f'PT_LOAD PH[{idx}] alignment not power of two: {p_align}')

        # Stock vpu33_4v.mbn contains zero-sized PT_LOAD marker entries (e.g. PH[10,12,14,16,18]).
        if p_memsz == 0:
            empty_load_indices.append(idx)
            continue

        if p_filesz > 0 and (p_offset > len(data) or p_filesz > len(data) - p_offset):
            raise ValueError(f'PT_LOAD PH[{idx}] file data out of bounds')
        end_pa = p_paddr + p_memsz
        if end_pa > (1 << 32):
            raise ValueError(f'PT_LOAD PH[{idx}] overflows 32-bit PA')

        if lowest_pa is None or p_paddr < lowest_pa:
            lowest_pa = p_paddr
        if end_pa > highest_end:
            highest_end = end_pa

        load_segments.append({
            'phdr_index': idx,
            'p_offset': p_offset,
            'p_vaddr': p_vaddr,
            'p_paddr': p_paddr,
            'file_bytes': p_filesz,
            'mem_bytes': p_memsz,
            'p_flags': p_flags,
            'p_align': p_align,
        })

    if len(hash_entries) != 1:
        raise ValueError(f'Expected exactly 1 Qualcomm hash segment, found {len(hash_entries)}')
    if not (1 <= len(load_segments) <= MAX_SEGMENTS):
        raise ValueError(f'Invalid nonempty PT_LOAD count: {len(load_segments)}')
    if lowest_pa is None or (lowest_pa & (PAGE - 1)) != 0:
        raise ValueError(f'Lowest PT_LOAD PA not 4 KiB aligned: {lowest_pa}')

    raw_span = highest_end - lowest_pa
    load_bytes = _align_up(highest_end, PAGE) - lowest_pa
    if load_bytes == 0 or load_bytes > CARVEOUT_BYTES:
        raise ValueError(
            f'Relocated VPU span 0x{load_bytes:x} exceeds video_region 0x{CARVEOUT_BYTES:x}'
        )
    if not (lowest_pa <= e_entry < highest_end):
        raise ValueError(f'Entry 0x{e_entry:08x} outside loaded PA span [0x{lowest_pa:08x}..0x{highest_end:08x})')

    # Verify non-overlapping relocated offsets inside video_region@9bb00000.
    occupied = []
    for seg in load_segments:
        dest_off = seg['p_paddr'] - lowest_pa
        dest_end = dest_off + seg['mem_bytes']
        if dest_end > CARVEOUT_BYTES:
            raise ValueError(f'Segment PH[{seg["phdr_index"]}] exceeds carveout')
        for start, stop in occupied:
            if dest_off < stop and start < dest_end:
                raise ValueError(f'Overlapping PT_LOAD segment PH[{seg["phdr_index"]}]')
        occupied.append((dest_off, dest_end))
        seg['dest_offset'] = dest_off
        seg['relocated_pa'] = CARVEOUT_PHYS + dest_off

    hash_idx, hash_off, hash_len = hash_entries[0]
    mdt_blob = data[:header_bytes] + data[hash_off:hash_off + hash_len]

    return {
        'mbn_bytes': len(data),
        'mbn_sha256': hashlib.sha256(data).hexdigest(),
        'elf_machine': e_machine,
        'elf_entry': e_entry,
        'elf_min_pa': lowest_pa,
        'elf_max_end': highest_end,
        'raw_span_bytes': raw_span,
        'load_bytes': load_bytes,
        'carveout_phys': CARVEOUT_PHYS,
        'carveout_bytes': CARVEOUT_BYTES,
        'headroom_bytes': CARVEOUT_BYTES - raw_span,
        'phdr_count': e_phnum,
        'hash_phdr_index': hash_idx,
        'hash_offset': hash_off,
        'hash_bytes': hash_len,
        'mdt_bytes': len(mdt_blob),
        'mdt_blob': mdt_blob,
        'empty_load_indices': empty_load_indices,
        'segments': load_segments,
    }


def build_vpu_pack(mbn_data: bytes, expected_mbn_sha256: str = '') -> tuple:
    """Build a deterministic `GVFWPK1` pack from signed `vpu33_4v.mbn` bytes."""
    parsed = parse_vpu_mbn(mbn_data)
    if expected_mbn_sha256 and parsed['mbn_sha256'].lower() != expected_mbn_sha256.lower():
        raise ValueError(
            f'Source .mbn SHA-256 mismatch: got {parsed["mbn_sha256"]}, expected {expected_mbn_sha256}'
        )

    out = bytearray(HEADER_BYTES)

    def append_aligned(blob: bytes) -> int:
        offset = len(out)
        aligned_end = _align_up(offset + len(blob), PAGE)
        if aligned_end > MAX_PACK_BYTES:
            raise ValueError(f'GVFWPK1 pack exceeds maximum capacity ({MAX_PACK_BYTES} B)')
        out.extend(blob)
        out.extend(bytes(aligned_end - len(out)))
        return offset

    mdt_offset = append_aligned(parsed['mdt_blob'])
    if mdt_offset != HEADER_BYTES:
        raise ValueError('Internal error: MDT must start at offset 4096')

    file_backed_count = 0
    bss_only_count = 0
    total_file_bytes = 0
    total_bss_bytes = 0

    for seg_i, seg in enumerate(parsed['segments']):
        if seg['file_bytes'] > 0:
            payload = mbn_data[seg['p_offset']:seg['p_offset'] + seg['file_bytes']]
            data_offset = append_aligned(payload)
            file_backed_count += 1
            total_file_bytes += seg['file_bytes']
        else:
            data_offset = 0
            bss_only_count += 1
        total_bss_bytes += seg['mem_bytes'] - seg['file_bytes']

        SEG_REC.pack_into(
            out,
            SEG_TABLE_OFFSET + seg_i * SEG_RECORD_BYTES,
            seg['phdr_index'],
            seg['dest_offset'],
            seg['mem_bytes'],
            seg['file_bytes'],
            data_offset,
            seg['p_paddr'],
            seg['p_flags'],
            0,
        )

    total_bytes = len(out)
    payload_sha256 = hashlib.sha256(out[HEADER_BYTES:]).digest()
    mbn_sha256_bytes = bytes.fromhex(parsed['mbn_sha256'])

    # Pack prefix [0..80), then mbn_sha256 [80..112), payload_sha256 [112..144).
    PACK_HDR_PREFIX.pack_into(
        out,
        0,
        MAGIC,
        total_bytes,
        FORMAT_VERSION,
        PACK_FLAG_RELOCATABLE,
        PAS_ID_IRIS_VPU,
        CARVEOUT_PHYS,
        CARVEOUT_BYTES,
        parsed['elf_machine'],
        parsed['elf_entry'],
        parsed['elf_min_pa'],
        parsed['load_bytes'],
        parsed['raw_span_bytes'],
        mdt_offset,
        parsed['mdt_bytes'],
        SEG_TABLE_OFFSET,
        len(parsed['segments']),
        parsed['phdr_count'],
        parsed['mbn_bytes'],
    )
    out[80:112] = mbn_sha256_bytes
    out[112:144] = payload_sha256

    # header_sha256 authenticates [0..144) || [176..4096) (prefix, digests, reserved, seg table, padding).
    hdr_hasher = hashlib.sha256()
    hdr_hasher.update(out[0:144])
    hdr_hasher.update(out[176:HEADER_BYTES])
    out[144:176] = hdr_hasher.digest()

    pack_bytes = bytes(out)
    pack_sha256 = hashlib.sha256(pack_bytes).hexdigest()

    meta = {
        'format': 'GVFWPK1',
        'format_version': FORMAT_VERSION,
        'pas_id': PAS_ID_IRIS_VPU,
        'carveout_phys': f'0x{CARVEOUT_PHYS:08x}',
        'carveout_bytes': CARVEOUT_BYTES,
        'elf_machine': f'0x{parsed["elf_machine"]:x}',
        'elf_entry': f'0x{parsed["elf_entry"]:08x}',
        'elf_min_pa': f'0x{parsed["elf_min_pa"]:08x}',
        'raw_span_bytes': parsed['raw_span_bytes'],
        'load_bytes': parsed['load_bytes'],
        'headroom_bytes': parsed['headroom_bytes'],
        'phdr_count': parsed['phdr_count'],
        'hash_phdr_index': parsed['hash_phdr_index'],
        'mdt_offset': mdt_offset,
        'mdt_bytes': parsed['mdt_bytes'],
        'segment_count': len(parsed['segments']),
        'empty_load_markers': parsed['empty_load_indices'],
        'file_backed_segments': file_backed_count,
        'bss_only_segments': bss_only_count,
        'total_file_bytes': total_file_bytes,
        'total_bss_bytes': total_bss_bytes,
        'mbn_bytes': parsed['mbn_bytes'],
        'mbn_sha256': parsed['mbn_sha256'],
        'pack_bytes': total_bytes,
        'pack_sha256': pack_sha256,
        'header_sha256': out[144:176].hex(),
        'payload_sha256': payload_sha256.hex(),
    }
    return pack_bytes, meta


def verify_vpu_pack(pack: bytes, expected_pack_sha256: str = '') -> dict:
    """Independently verify a `GVFWPK1` container byte-for-byte."""
    if len(pack) < HEADER_BYTES or len(pack) > MAX_PACK_BYTES or (len(pack) % PAGE) != 0:
        raise ValueError(f'Invalid GVFWPK1 pack size: {len(pack)}')
    if expected_pack_sha256 and hashlib.sha256(pack).hexdigest().lower() != expected_pack_sha256.lower():
        raise ValueError('GVFWPK1 pack SHA-256 mismatch')

    (
        magic,
        total_bytes,
        version,
        flags,
        pas_id,
        carveout_phys,
        carveout_bytes,
        elf_machine,
        elf_entry,
        elf_min_pa,
        load_bytes,
        raw_span_bytes,
        mdt_offset,
        mdt_bytes,
        seg_table_offset,
        seg_count,
        phdr_count,
        mbn_bytes,
    ) = PACK_HDR_PREFIX.unpack_from(pack, 0)

    if magic != MAGIC or total_bytes != len(pack) or version != FORMAT_VERSION:
        raise ValueError('Invalid GVFWPK1 magic, length, or version')
    if flags != PACK_FLAG_RELOCATABLE or pas_id != PAS_ID_IRIS_VPU:
        raise ValueError('Invalid GVFWPK1 flags or PAS ID')
    if carveout_phys != CARVEOUT_PHYS or carveout_bytes != CARVEOUT_BYTES:
        raise ValueError('Invalid GVFWPK1 video_region carveout')
    if elf_machine != EXPECTED_ELF_MACHINE or seg_table_offset != SEG_TABLE_OFFSET:
        raise ValueError('Invalid GVFWPK1 machine or segment table offset')
    if not (1 <= seg_count <= MAX_SEGMENTS) or mdt_offset != HEADER_BYTES or mdt_bytes < ELF32.size:
        raise ValueError('Invalid GVFWPK1 segment count or MDT header bounds')
    if any(pack[176:SEG_TABLE_OFFSET]):
        raise ValueError('Non-zero reserved bytes in GVFWPK1 header')
    tail_off = SEG_TABLE_OFFSET + seg_count * SEG_RECORD_BYTES
    if tail_off > HEADER_BYTES or any(pack[tail_off:HEADER_BYTES]):
        raise ValueError('Non-zero trailing header padding in GVFWPK1')

    hdr_hasher = hashlib.sha256()
    hdr_hasher.update(pack[0:144])
    hdr_hasher.update(pack[176:HEADER_BYTES])
    if hdr_hasher.digest() != pack[144:176]:
        raise ValueError('GVFWPK1 header_sha256 mismatch')
    if hashlib.sha256(pack[HEADER_BYTES:]).digest() != pack[112:144]:
        raise ValueError('GVFWPK1 payload_sha256 mismatch')

    if mdt_offset + mdt_bytes > len(pack):
        raise ValueError('GVFWPK1 MDT out of bounds')
    mdt_end = _align_up(mdt_offset + mdt_bytes, PAGE)
    if mdt_end > len(pack) or any(pack[mdt_offset + mdt_bytes:mdt_end]):
        raise ValueError('Non-zero padding after GVFWPK1 MDT')

    mdt = pack[mdt_offset:mdt_offset + mdt_bytes]
    h = ELF32.unpack_from(mdt, 0)
    if (
        h[0][:7] != b'\x7fELF\x01\x01\x01'
        or h[1] != 2
        or h[2] != EXPECTED_ELF_MACHINE
        or h[3] != 1
        or h[4] != elf_entry
        or h[5] != ELF32.size
        or h[8] != ELF32.size
        or h[9] != PHDR32.size
        or h[10] != phdr_count
    ):
        raise ValueError('GVFWPK1 MDT ELF32 header mismatch')

    elf_hdr_bytes = ELF32.size + phdr_count * PHDR32.size
    if elf_hdr_bytes > mdt_bytes:
        raise ValueError('GVFWPK1 MDT truncated program headers')
    phdrs = [PHDR32.unpack_from(mdt, ELF32.size + i * PHDR32.size) for i in range(phdr_count)]
    if phdrs[0][0] != 0 or phdrs[0][1] != 0 or phdrs[0][4] != elf_hdr_bytes or phdrs[0][5] != 0:
        raise ValueError('GVFWPK1 MDT PH[0] invalid')

    hash_count = 0
    expected_segs = []
    for idx in range(1, phdr_count):
        p_type, _p_off, _p_va, p_pa, p_filesz, p_memsz, p_flags, _p_align = phdrs[idx]
        if (p_flags & PF_QCOM_TYPE_MASK) == PF_QCOM_HASH:
            if p_type != 0 or p_filesz == 0 or p_filesz != p_memsz or elf_hdr_bytes + p_filesz != mdt_bytes:
                raise ValueError('GVFWPK1 MDT hash segment mismatch')
            hash_count += 1
            continue
        if p_type != 1 or not (p_flags & PF_QCOM_RELOCATABLE) or p_filesz > p_memsz:
            raise ValueError(f'GVFWPK1 MDT invalid PT_LOAD PH[{idx}]')
        if p_memsz == 0:
            continue
        expected_segs.append((idx, p_pa, p_memsz, p_filesz, p_flags))

    if hash_count != 1 or len(expected_segs) != seg_count:
        raise ValueError('GVFWPK1 MDT hash/segment count mismatch')

    cursor = mdt_end
    occupied = []
    max_end = 0
    for i, (exp_idx, exp_pa, exp_memsz, exp_filesz, exp_flags) in enumerate(expected_segs):
        ph_i, dest_off, mem_b, file_b, data_off, p_pa, p_fl, rsvd = SEG_REC.unpack_from(
            pack, SEG_TABLE_OFFSET + i * SEG_RECORD_BYTES
        )
        if (
            ph_i != exp_idx
            or p_pa != exp_pa
            or dest_off != exp_pa - elf_min_pa
            or mem_b != exp_memsz
            or file_b != exp_filesz
            or p_fl != exp_flags
            or rsvd != 0
        ):
            raise ValueError(f'GVFWPK1 segment record {i} disagrees with MDT ELF32')
        dest_end = dest_off + mem_b
        if dest_end > carveout_bytes:
            raise ValueError(f'GVFWPK1 segment {i} exceeds carveout')
        for start, stop in occupied:
            if dest_off < stop and start < dest_end:
                raise ValueError(f'GVFWPK1 overlapping segment {i}')
        occupied.append((dest_off, dest_end))
        if dest_end > max_end:
            max_end = dest_end
        if file_b > 0:
            if data_off != cursor or data_off + file_b > len(pack):
                raise ValueError(f'GVFWPK1 segment {i} payload offset mismatch')
            seg_end = _align_up(data_off + file_b, PAGE)
            if seg_end > len(pack) or any(pack[data_off + file_b:seg_end]):
                raise ValueError(f'GVFWPK1 segment {i} trailing padding non-zero')
            cursor = seg_end
        elif data_off != 0:
            raise ValueError(f'GVFWPK1 BSS segment {i} has non-zero data_offset')

    if cursor != len(pack):
        raise ValueError(f'GVFWPK1 trailing bytes: cursor={cursor}, len={len(pack)}')
    if max_end != raw_span_bytes or _align_up(max_end, PAGE) != load_bytes or load_bytes > carveout_bytes:
        raise ValueError('GVFWPK1 load_bytes/raw_span_bytes mismatch')

    return {
        'pack_bytes': len(pack),
        'pack_sha256': hashlib.sha256(pack).hexdigest(),
        'mbn_bytes': mbn_bytes,
        'mbn_sha256': pack[80:112].hex(),
        'mdt_bytes': mdt_bytes,
        'segment_count': seg_count,
        'load_bytes': load_bytes,
        'raw_span_bytes': raw_span_bytes,
    }


def format_pin_header(pack: bytes) -> str:
    """Generate a C/C++ digest-only pin header (zero vendor firmware bytes)."""
    digest = hashlib.sha256(pack).digest()
    lines = []
    for i in range(0, 32, 8):
        lines.append('    ' + ', '.join(f'0x{b:02x}u' for b in digest[i:i + 8]) + (',' if i < 24 else ''))
    return (
        '/* SPDX-License-Identifier: BSD-2-Clause-Patent */\n'
        '/* Generated by build-ace5-vpu-pack.py; digest pin only, no firmware bytes. */\n'
        '#ifndef GIULIA_VPU_FIRMWARE_PIN_H\n'
        '#define GIULIA_VPU_FIRMWARE_PIN_H\n'
        f'#define GIVP_FIRMWARE_PACK_BYTES {len(pack)}u\n'
        'static const unsigned char givp_firmware_pack_sha256[32] = {\n'
        + '\n'.join(lines)
        + '\n};\n'
        '#endif\n'
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', type=Path, help='Path to stock vpu33_4v.mbn (read-only)')
    parser.add_argument('--out', type=Path, help='Destination GVFWPK1 .pack path')
    parser.add_argument('--meta-out', type=Path, help='Optional JSON metadata output path')
    parser.add_argument('--pin-header', type=Path, help='Optional C digest pin header output path')
    parser.add_argument(
        '--expect-mbn-sha256',
        default='',
        help='Optional expected SHA-256 hex digest for input .mbn (use "stock" for Ace 5 PKG110 pin)',
    )
    parser.add_argument('--verify', type=Path, help='Verify an existing GVFWPK1 .pack file and exit')
    parser.add_argument('--force', action='store_true', help='Allow overwriting existing output files')
    args = parser.parse_args()

    if args.verify:
        info = verify_vpu_pack(args.verify.read_bytes())
        print(json.dumps(info, indent=2))
        return 0

    if not args.input:
        parser.error('--input is required unless --verify is used')

    expected = STOCK_VPU33_SHA256 if args.expect_mbn_sha256.lower() == 'stock' else args.expect_mbn_sha256
    mbn_bytes = args.input.read_bytes()
    pack, meta = build_vpu_pack(mbn_bytes, expected_mbn_sha256=expected)
    verify_vpu_pack(pack, expected_pack_sha256=meta['pack_sha256'])

    if args.out:
        if args.out.exists() and not args.force and args.out.read_bytes() != pack:
            parser.error(f'Refusing to overwrite different pack at {args.out} (use --force)')
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(pack)

    if args.meta_out:
        args.meta_out.parent.mkdir(parents=True, exist_ok=True)
        args.meta_out.write_text(json.dumps(meta, indent=2) + '\n', encoding='utf-8', newline='\n')

    if args.pin_header:
        args.pin_header.parent.mkdir(parents=True, exist_ok=True)
        args.pin_header.write_text(format_pin_header(pack), encoding='utf-8', newline='\n')

    print(json.dumps(meta, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
