#!/usr/bin/env python3
"""Append a verified WCN7850 GBFWPK1 pack as a bounded DarwinBoot __BT_FW segment.

Derived from scripts/embed-gpu-firmware.py and scripts/embed-audio-firmware.py,
kept completely independent so mixed kernels can carry __WIFI_FW, __GPU_FW,
__AUDIO_FW, and __BT_FW simultaneously without affecting kernels built without
__BT_FW.

Vendor firmware bytes never enter source control or kernel CI artifacts.
Existing load commands and file offsets are preserved; only unused header
padding and the end of the Mach-O image are used.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

MAGIC = b'GBFWPK1\x00'
PACK_VERSION = 1
CHIP_WCN7850 = 0x40170200
HEADER_BYTES = 64
ENTRY_BYTES = 112
MIN_PACK_BYTES = 8192
MAX_PACK_BYTES = 2 * 1024 * 1024
KERNEL_MARKER = b'GIULIA BT: firmware pack mapped read-only and digest verified'


def validate_pack_container(pack: bytes, expected_sha256: bytes = None):
    def require(ok, message):
        if not ok:
            raise ValueError(message)

    require(MIN_PACK_BYTES <= len(pack) <= MAX_PACK_BYTES and len(pack) % 4096 == 0,
            'Invalid GBFWPK1 container size or alignment')
    require(pack[:8] == MAGIC, 'Invalid GBFWPK1 magic')
    version, soc_id, pack_bytes, asset_count, hdr_bytes, ent_bytes = struct.unpack_from('<6I', pack, 8)
    require(version == PACK_VERSION, 'Unsupported GBFWPK1 version')
    require(soc_id == CHIP_WCN7850, 'Unexpected GBFWPK1 chip_soc_id')
    require(pack_bytes == len(pack), 'GBFWPK1 pack_bytes mismatch')
    require(1 <= asset_count <= 32, 'Invalid GBFWPK1 asset_count')
    require(hdr_bytes == HEADER_BYTES and ent_bytes == ENTRY_BYTES, 'Invalid GBFWPK1 table geometry')
    body_digest = hashlib.sha256(pack[HEADER_BYTES:]).digest()
    require(body_digest == pack[32:64], 'GBFWPK1 body SHA-256 mismatch')
    full_digest = hashlib.sha256(pack).digest()
    if expected_sha256 is not None:
        require(len(expected_sha256) == 32 and full_digest == expected_sha256,
                'GBFWPK1 pack SHA-256 mismatch')
    return full_digest, asset_count


def append_pack(kernel: bytes, pack: bytes, expected_sha256: bytes = None, required: bool = True):
    def require(ok, message):
        if not ok:
            raise ValueError(message)

    digest, asset_count = validate_pack_container(pack, expected_sha256)
    require(len(kernel) >= 32, 'Truncated kernel')
    magic, cpu, subtype, kind, count, size, _, _ = struct.unpack_from('<8I', kernel)
    require((magic, cpu, subtype, kind) == (0xfeedfacf, 0x100000c, 0, 2), 'Expected ARM64 executable')
    require(0 < count < 128 and size <= len(kernel) - 32, 'Invalid Mach-O commands')
    if required:
        require(KERNEL_MARKER in kernel,
                'Kernel does not contain the Wave 8E Bluetooth __BT_FW firmware loader')

    end = 32 + size
    require(end + 72 <= len(kernel) and not any(kernel[end : end + 72]),
            'No zero header space for __BT_FW segment')
    at = 32
    segments = []
    first_data = len(kernel)
    for _ in range(count):
        require(at + 8 <= end, 'Truncated load command')
        command, length = struct.unpack_from('<II', kernel, at)
        require(length >= 8 and not length % 8 and length <= end - at, 'Invalid load command')
        if command == 0x1d:
            raise ValueError('Signed kernel must not be modified')
        if command == 0x19:
            require(length >= 72, 'Truncated segment')
            _, _, name, va, vm, off, amount, _maximum, _initial, sections, _flags = (
                struct.unpack_from('<II16sQQQQiiII', kernel, at)
            )
            require(name.rstrip(b'\0') != b'__BT_FW', '__BT_FW segment already present')
            require(length == 72 + 80 * sections, 'Invalid section table')
            require(off <= len(kernel) and amount <= len(kernel) - off, 'Segment file bounds')
            if vm:
                require(amount <= vm and va <= 2**64 - vm, 'Segment virtual bounds')
                for start, stop in segments:
                    require(va >= stop or va + vm <= start, 'Overlapping kernel segments')
                segments.append((va, va + vm))
                if off:
                    first_data = min(first_data, off)
            for i in range(sections):
                section = at + 72 + i * 80
                secsize = struct.unpack_from('<Q', kernel, section + 40)[0]
                secoff = struct.unpack_from('<I', kernel, section + 48)[0]
                if secsize and secoff:
                    first_data = min(first_data, secoff)
        at += length

    require(at == end and segments and end + 72 <= first_data, 'Header padding overlaps a section')
    align = lambda n: (n + 0x3fff) & ~0x3fff
    va = align(max(stop for _, stop in segments))
    offset = align(len(kernel))
    vm = align(len(pack))
    require(va + vm < 2**64 and va + vm - (min(x for x, _ in segments) & ~0x1ffffff) <= 0x20000000 - 0x200000,
            'Firmware exceeds the bounded loader image window')

    output = bytearray(kernel)
    output[end : end + 72] = struct.pack(
        '<II16sQQQQiiII', 0x19, 72, b'__BT_FW', va, vm, offset, len(pack), 1, 1, 0, 0
    )
    struct.pack_into('<II', output, 16, count + 1, size + 72)
    output.extend(bytes(offset - len(output)))
    output.extend(pack)
    return bytes(output), {
        'segment': '__BT_FW',
        'virtual_address': hex(va),
        'virtual_bytes': vm,
        'file_offset': offset,
        'bytes': len(pack),
        'asset_count': asset_count,
        'sha256': digest.hex(),
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, required=True)
    p.add_argument('--pack', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--manifest', type=Path,
                   help='Optional GBFWPK1 .json manifest whose pack_sha256 must match')
    p.add_argument('--sha256', help='Optional expected 64-hex-char SHA-256 of pack')
    a = p.parse_args()

    if a.out.exists() or a.out.with_suffix('.json').exists():
        p.error('Output already exists')

    expected = None
    if a.manifest:
        m = json.loads(a.manifest.read_text(encoding='utf-8'))
        expected = bytes.fromhex(m['pack_sha256'])
    if a.sha256:
        explicit = bytes.fromhex(a.sha256)
        if expected is not None and expected != explicit:
            p.error('--sha256 disagrees with --manifest pack_sha256')
        expected = explicit

    kernel = a.kernel.read_bytes()
    pack = a.pack.read_bytes()
    meta_path = a.kernel.with_suffix('.json')
    metadata = None
    if meta_path.is_file():
        metadata = json.loads(meta_path.read_text(encoding='utf-8'))
        if metadata.get('output_sha256') != hashlib.sha256(kernel).hexdigest() or metadata.get('boot_args_bytes') != 736:
            p.error('Kernel handoff metadata mismatch')

    output, firmware = append_pack(kernel, pack, expected_sha256=expected, required=True)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(output)
    out_sha256 = hashlib.sha256(output).hexdigest()
    if metadata is not None:
        metadata.update(
            pre_bt_firmware_sha256=metadata['output_sha256'],
            output_sha256=out_sha256,
            bt_firmware=firmware,
            bt_firmware_included=True,
        )
        a.out.with_suffix('.json').write_text(json.dumps(metadata, indent=2) + '\n',
                                              encoding='utf-8', newline='\n')
    print(json.dumps({'output': str(a.out), 'sha256': out_sha256, 'firmware': firmware}, indent=2))


if __name__ == '__main__':
    main()
