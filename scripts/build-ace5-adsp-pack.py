#!/usr/bin/env python3
"""Build a deterministic SM8650 Ace 5 (giulia) ADSP GAFWPK1 firmware pack.

Reads any local Ace 5 `adsp/` directory strictly read-only, validates
`adsp_dtb.mdt` (PAS 36 inside [0x9de80000..0x9df00000)) and `adsp.mdt`
(PAS 1 inside [0x9df00000..0xa3180000)) ELF32 segments, checks PT_LOAD bounds
and SHA-256 digests, builds a deterministic GAFWPK1 pack matching
`ios16/audio/giulia_audio_boot.h`, and emits `firmware.pack.json`.

Never loads, authenticates, or executes firmware.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from ios16_audio_firmware import (
    ELF32,
    MAX_BUNDLE_BYTES,
    MAX_FILE_BYTES,
    PHDR32,
    PT_LOAD,
    QCOM_MDT_TYPE_HASH,
    QCOM_MDT_TYPE_MASK,
    verify_firmware,
)
from ios16_audio_pack import (
    IMAGE_LIMITS,
    IMAGE_NAMES,
    MAGIC,
    MAX_PACK_BYTES,
    MAX_SEGMENTS,
    PAGE,
    build_pack,
    pin_header,
)

IMAGE_SPECS = (
    {
        'path': IMAGE_NAMES[0],
        'pas_id': IMAGE_LIMITS[0][0],
        'base': IMAGE_LIMITS[0][1],
        'bytes': IMAGE_LIMITS[0][2],
        'elf_machine': 1,
    },
    {
        'path': IMAGE_NAMES[1],
        'pas_id': IMAGE_LIMITS[1][0],
        'base': IMAGE_LIMITS[1][1],
        'bytes': IMAGE_LIMITS[1][2],
        'elf_machine': 164,
    },
)

VERSION_TAG_RE = re.compile(
    rb'(QC_IMAGE_VERSION_STRING|OEM_IMAGE_VERSION_STRING|IMAGE_VARIANT_STRING)=([A-Za-z0-9._+-]{1,128})'
)


def _align_page(n):
    return (n + PAGE - 1) // PAGE * PAGE


def _read_regular_file(root, name, *, max_bytes=MAX_FILE_BYTES):
    path = root / name
    if path.is_symlink() or path.resolve().parent != root:
        raise ValueError(f'Firmware file escapes directory or is a symlink: {name}')
    if not path.is_file():
        raise ValueError(f'Missing firmware file: {name}')
    size = path.stat().st_size
    if size <= 0 or size > max_bytes:
        raise ValueError(f'Invalid firmware file size ({size} B): {name}')
    data = path.read_bytes()
    if len(data) != size:
        raise ValueError(f'Firmware file size changed while reading: {name}')
    return data, hashlib.sha256(data).hexdigest()


def _parse_and_validate_mdt(name, data, spec):
    """Validate compact split-ELF MDT matching giulia_audio_boot.h:gab_validate()."""
    if len(data) < ELF32.size:
        raise ValueError(f'Truncated ELF32 header: {name}')
    hdr = ELF32.unpack_from(data)
    ident, elf_type, machine, version, entry = hdr[:5]
    phoff, ehsize, phsize, phnum = hdr[5], hdr[8], hdr[9], hdr[10]
    if (ident[:7] != b'\x7fELF\x01\x01\x01' or elf_type != 2 or version != 1
            or machine != spec['elf_machine']):
        raise ValueError(f'Unsupported ELF32 encoding/type/machine: {name}')
    if (phoff != ELF32.size or ehsize != ELF32.size or phsize != PHDR32.size
            or not 3 <= phnum <= MAX_SEGMENTS):
        raise ValueError(f'Invalid ELF32 program header geometry: {name}')
    header_bytes = ELF32.size + phnum * PHDR32.size
    if header_bytes > len(data):
        raise ValueError(f'Truncated ELF32 program header table: {name}')

    phdrs = [PHDR32.unpack_from(data, phoff + i * phsize) for i in range(phnum)]
    p0 = phdrs[0]
    if p0[0] != 0 or p0[1] != 0 or p0[4] != header_bytes or p0[5] != 0:
        raise ValueError(f'Invalid ELF32 header segment PHDR[0]: {name}')

    base = spec['base']
    capacity = spec['bytes']
    end_limit = base + capacity
    hash_entries = []
    loads = []
    ranges = []

    for idx in range(1, phnum):
        kind, _off, _vaddr, paddr, filesz, memsz, flags, align = phdrs[idx]
        if (flags & QCOM_MDT_TYPE_MASK) == QCOM_MDT_TYPE_HASH:
            if kind != 0 or filesz == 0 or memsz != filesz:
                raise ValueError(f'Invalid Qualcomm hash segment PHDR[{idx}]: {name}')
            hash_entries.append((idx, filesz))
            continue
        if kind != PT_LOAD:
            raise ValueError(f'Unsupported non-PT_LOAD segment PHDR[{idx}] kind={kind}: {name}')
        if memsz == 0 or filesz > memsz:
            raise ValueError(f'Invalid PT_LOAD filesz/memsz in PHDR[{idx}]: {name}')
        if (flags & 0x08000000) == 0:
            raise ValueError(f'Non-relocatable PT_LOAD PHDR[{idx}]: {name}')
        seg_end = paddr + memsz
        if seg_end > (1 << 32) or paddr < base or seg_end > end_limit:
            raise ValueError(
                f'PT_LOAD PHDR[{idx}] [0x{paddr:x}..0x{seg_end:x}) escapes '
                f'[0x{base:x}..0x{end_limit:x}): {name}'
            )
        if align and (align & (align - 1)):
            raise ValueError(f'Non-power-of-two p_align in PHDR[{idx}]: {name}')
        if any(paddr < b and a < seg_end for a, b in ranges):
            raise ValueError(f'Overlapping PT_LOAD segment PHDR[{idx}]: {name}')
        ranges.append((paddr, seg_end))
        seg = {
            'index': idx,
            'physical': paddr,
            'bytes': memsz,
            'file_bytes': filesz,
            'flags': flags,
        }
        if filesz > 0:
            seg['path'] = f'{name[:-4]}.b{idx:02d}'
        loads.append(seg)

    if len(hash_entries) != 1:
        raise ValueError(f'Expected exactly 1 Qualcomm hash segment, found {len(hash_entries)}: {name}')
    hash_index, hash_bytes = hash_entries[0]
    if header_bytes + hash_bytes != len(data):
        raise ValueError(
            f'Compact MDT length mismatch ({len(data)} != {header_bytes} + {hash_bytes}): {name}'
        )
    if not loads or not any(s['file_bytes'] > 0 for s in loads):
        raise ValueError(f'No nonzero PT_LOAD payload segments: {name}')

    load_min = min(s['physical'] for s in loads)
    load_end = max(s['physical'] + s['bytes'] for s in loads)
    if load_min % PAGE != 0:
        raise ValueError(f'PT_LOAD lowest physical address 0x{load_min:x} is not 4 KiB aligned: {name}')
    if not load_min <= entry < load_end:
        raise ValueError(f'ELF entry 0x{entry:x} outside [0x{load_min:x}..0x{load_end:x}): {name}')
    load_bytes = _align_page(load_end) - load_min
    if load_bytes > capacity:
        raise ValueError(f'Relocated load span {load_bytes} exceeds carveout {capacity}: {name}')

    return {
        'path': name,
        'pas_id': spec['pas_id'],
        'base': base,
        'bytes': capacity,
        'elf_machine': machine,
        'entry': entry,
        'program_headers': phnum,
        'header_bytes': header_bytes,
        'hash_index': hash_index,
        'hash_bytes': hash_bytes,
        'metadata_bytes': len(data),
        'load_min': load_min,
        'load_end': load_end,
        'load_bytes': load_bytes,
        'segments': loads,
    }


def _scan_version_strings(blob, found):
    for match in VERSION_TAG_RE.finditer(blob):
        key = match.group(1).decode('ascii')
        val = match.group(2).decode('ascii')
        found.setdefault(key, val)


def _inspect_optional_duplicates(root, parsed_images, mdt_bytes):
    duplicates = []
    for info in parsed_images:
        stem = info['path'][:-4]
        b00_name = f'{stem}.b00'
        bhash_name = f'{stem}.b{info["hash_index"]:02d}'
        mdt = mdt_bytes[info['path']]
        hdr_len = info['header_bytes']
        for dup_name, expected_slice in (
            (b00_name, mdt[:hdr_len]),
            (bhash_name, mdt[hdr_len:]),
        ):
            p = root / dup_name
            if not p.exists():
                continue
            data, digest = _read_regular_file(root, dup_name)
            if data != expected_slice:
                raise ValueError(
                    f'Split duplicate {dup_name} disagrees with compact {info["path"]}'
                )
            duplicates.append({
                'path': dup_name,
                'bytes': len(data),
                'sha256': digest,
                'matches_mdt': True,
            })
    duplicates.sort(key=lambda item: item['path'])
    return duplicates


def _inspect_pd_sidecars(root):
    sidecars = []
    for entry in sorted(root.iterdir(), key=lambda p: p.name):
        if not entry.name.endswith('.jsn'):
            continue
        if entry.is_symlink() or entry.resolve().parent != root or not entry.is_file():
            raise ValueError(f'Invalid PD sidecar file: {entry.name}')
        data = entry.read_bytes()
        record = {
            'path': entry.name,
            'bytes': len(data),
            'sha256': hashlib.sha256(data).hexdigest(),
        }
        try:
            parsed = json.loads(data.decode('utf-8'))
            sr = parsed.get('sr_service')
            if isinstance(sr, dict):
                if isinstance(sr.get('domain'), str):
                    record['domain'] = sr['domain']
                if isinstance(sr.get('subdomain'), str):
                    record['subdomain'] = sr['subdomain']
        except (UnicodeDecodeError, json.JSONDecodeError):
            pass
        sidecars.append(record)
    return sidecars


def _verify_pack_wire_header(pack, expected_images):
    """Independent wire-format sanity check matching giulia_audio_boot.h."""
    if len(pack) < PAGE or len(pack) > MAX_PACK_BYTES or len(pack) % PAGE != 0:
        raise ValueError('Built GAFWPK1 pack violates size/page alignment')
    if pack[:8] != MAGIC:
        raise ValueError('Built GAFWPK1 pack magic mismatch')
    total_bytes, image_count, seg_count, version, img_off, seg_off = struct.unpack_from('<6I', pack, 8)
    expected_segs = sum(len(im['segments']) for im in expected_images)
    if (total_bytes != len(pack) or image_count != 2 or seg_count != expected_segs
            or version != 1 or img_off != 64 or seg_off != 192):
        raise ValueError('Built GAFWPK1 header mismatch')
    image_offsets = []
    for idx, im in enumerate(expected_images):
        rec = struct.unpack_from('<10I', pack, 64 + idx * 64)
        pas_id, base, cap, meta_off, meta_bytes, first_seg, cnt, load_bytes, entry, reloc = rec
        if (pas_id != im['pas_id'] or base != im['base'] or cap != im['bytes']
                or meta_bytes != im['metadata_bytes'] or cnt != len(im['segments'])
                or load_bytes != im['load_bytes'] or entry != im['entry'] or reloc != 1):
            raise ValueError(f'Built GAFWPK1 image[{idx}] descriptor mismatch')
        image_offsets.append((meta_off, first_seg))
    return image_offsets


def build_ace5_adsp_pack(adsp_dir, *, expected_sha256=None):
    """Validate an Ace 5 SM8650 `adsp/` directory and build its GAFWPK1 pack + manifest."""
    root = Path(adsp_dir)
    if not root.is_dir():
        raise ValueError(f'ADSP firmware directory does not exist: {root}')
    root = root.resolve()

    parsed_images = []
    mdt_bytes = {}
    file_records = []
    total_file_bytes = 0
    version_strings = {}

    for spec in IMAGE_SPECS:
        mdt_name = spec['path']
        data, digest = _read_regular_file(root, mdt_name)
        info = _parse_and_validate_mdt(mdt_name, data, spec)
        parsed_images.append(info)
        mdt_bytes[mdt_name] = data
        file_records.append({'path': mdt_name, 'bytes': len(data), 'sha256': digest})
        total_file_bytes += len(data)

        for seg in info['segments']:
            if seg['file_bytes'] == 0:
                continue
            seg_name = seg['path']
            seg_data, seg_digest = _read_regular_file(root, seg_name)
            if len(seg_data) != seg['file_bytes']:
                raise ValueError(
                    f'PT_LOAD payload size mismatch for {seg_name}: '
                    f'file={len(seg_data)} != p_filesz={seg["file_bytes"]}'
                )
            _scan_version_strings(seg_data, version_strings)
            file_records.append({'path': seg_name, 'bytes': len(seg_data), 'sha256': seg_digest})
            total_file_bytes += len(seg_data)
            if total_file_bytes > MAX_BUNDLE_BYTES:
                raise ValueError('Total PAS firmware assets exceed 128 MiB limit')

    file_records.sort(key=lambda item: item['path'])
    firmware_manifest = {
        'images': [
            {
                'path': spec['path'],
                'pas_id': spec['pas_id'],
                'base': spec['base'],
                'bytes': spec['bytes'],
            }
            for spec in IMAGE_SPECS
        ],
        'files': file_records,
    }

    verified = verify_firmware(root, firmware_manifest)
    pack = build_pack(root, firmware_manifest)
    image_offsets = _verify_pack_wire_header(pack, parsed_images)
    pack_sha256 = hashlib.sha256(pack).hexdigest()
    if expected_sha256 is not None:
        norm = expected_sha256.strip().lower()
        if not re.fullmatch(r'[0-9a-f]{64}', norm):
            raise ValueError('Invalid --expected-sha256 format (expected 64 lowercase hex chars)')
        if pack_sha256 != norm:
            raise ValueError(f'Pack SHA-256 mismatch: actual={pack_sha256} expected={norm}')

    duplicates = _inspect_optional_duplicates(root, parsed_images, mdt_bytes)
    pd_sidecars = _inspect_pd_sidecars(root)

    verified_by_path = {im['path']: im for im in verified['images']}
    manifest_images = []
    for idx, info in enumerate(parsed_images):
        v = verified_by_path[info['path']]
        meta_off, first_seg = image_offsets[idx]
        manifest_images.append({
            'path': info['path'],
            'pas_id': info['pas_id'],
            'base': info['base'],
            'base_hex': f'0x{info["base"]:08x}',
            'capacity': info['bytes'],
            'capacity_hex': f'0x{info["bytes"]:x}',
            'entry': info['entry'],
            'entry_hex': f'0x{info["entry"]:08x}',
            'elf_machine': info['elf_machine'],
            'program_headers': info['program_headers'],
            'metadata_offset': meta_off,
            'metadata_bytes': info['metadata_bytes'],
            'first_segment': first_seg,
            'load_segments': v['load_segments'],
            'payload_files': v['payload_files'],
            'bss_segments': v['bss_segments'],
            'hash_segments': v['hash_segments'],
            'payload_bytes': v['payload_bytes'],
            'load_min': info['load_min'],
            'load_min_hex': f'0x{info["load_min"]:08x}',
            'load_end': info['load_end'],
            'load_end_hex': f'0x{info["load_end"]:08x}',
            'load_bytes': info['load_bytes'],
            'load_bytes_hex': f'0x{info["load_bytes"]:x}',
        })

    manifest = {
        'schema': 1,
        'board': 'giulia',
        'soc': 'SM8650',
        'format': 'GAFWPK1',
        'source_dir_name': root.name,
        'image_version': dict(sorted(version_strings.items())),
        'package': {
            'format': 'GAFWPK1',
            'bytes': len(pack),
            'sha256': pack_sha256,
            'input_file_count': len(file_records),
            'input_total_bytes': total_file_bytes,
            'segment_count': sum(im['load_segments'] for im in manifest_images),
            'header_bytes': PAGE,
            'page_bytes': PAGE,
        },
        'images': manifest_images,
        'files': file_records,
        'split_mdt_duplicates': duplicates,
        'pd_sidecars': pd_sidecars,
    }
    return pack, manifest


def render_manifest_json(manifest):
    return json.dumps(manifest, indent=2) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--adsp-dir', type=Path, required=True,
                        help='Local Ace 5 SM8650 adsp/ directory (read-only)')
    parser.add_argument('--out-pack', type=Path,
                        help='Output GAFWPK1 binary pack path')
    parser.add_argument('--out-manifest', type=Path,
                        help='Output firmware.pack.json manifest path')
    parser.add_argument('--pin-header', type=Path,
                        help='Optional C SHA-256 pin header output path')
    parser.add_argument('--expected-sha256', type=str,
                        help='Fail unless built GAFWPK1 SHA-256 matches this hex digest')
    parser.add_argument('--force', action='store_true',
                        help='Allow overwriting an existing different --out-pack')
    parser.add_argument('--check-only', action='store_true',
                        help='Validate and build in memory without writing output files')
    args = parser.parse_args(argv)

    pack, manifest = build_ace5_adsp_pack(args.adsp_dir, expected_sha256=args.expected_sha256)
    manifest_text = render_manifest_json(manifest)

    if not args.check_only:
        if args.out_pack is not None:
            if args.out_pack.exists() and not args.force and args.out_pack.read_bytes() != pack:
                raise ValueError('Refusing to overwrite a different existing GAFWPK1 pack (use --force)')
            args.out_pack.parent.mkdir(parents=True, exist_ok=True)
            args.out_pack.write_bytes(pack)

        manifest_path = args.out_manifest
        if manifest_path is None and args.out_pack is not None:
            manifest_path = args.out_pack.parent / 'firmware.pack.json'
        if manifest_path is not None:
            manifest_path.parent.mkdir(parents=True, exist_ok=True)
            manifest_path.write_text(manifest_text, encoding='utf-8', newline='\n')

        if args.pin_header is not None:
            args.pin_header.parent.mkdir(parents=True, exist_ok=True)
            args.pin_header.write_text(pin_header(pack), encoding='utf-8', newline='\n')

    pkg = manifest['package']
    qc_ver = manifest['image_version'].get('QC_IMAGE_VERSION_STRING', 'unknown')
    print(
        f'Ace 5 ADSP GAFWPK1: {pkg["bytes"]} bytes, {pkg["input_file_count"]} PAS files, '
        f'{pkg["segment_count"]} PT_LOAD segments, SHA256 {pkg["sha256"]} ({qc_ver})'
    )
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
