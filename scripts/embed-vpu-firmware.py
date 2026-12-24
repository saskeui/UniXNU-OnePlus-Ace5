#!/usr/bin/env python3
"""Append a verified SM8650 Iris VPU v3.3 GVFWPK1 pack as a DarwinBoot __VPU_FW segment.

Follows the exact `embed-gpu-firmware.py` / `embed-audio-firmware.py` Mach-O
embedding contract so mixed kernels can carry `__WIFI_FW`, `__GPU_FW`,
`__AUDIO_FW`, and `__VPU_FW` independently without disturbing existing load
commands, section offsets, or code signatures.

Vendor firmware bytes never enter source control or the kernel CI artifact.
Only unused header padding and the 16 KiB-aligned tail of the Mach-O image are
used.
"""
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

GVFWPK_MAGIC = b'GVFWPK1\0'
SEGMENT_NAME = b'__VPU_FW'
MAX_PACK_BYTES = 16 * 1024 * 1024
PAGE_4K = 4096
PAGE_16K = 16384
LOADER_WINDOW_BYTES = 0x20000000 - 0x200000


def _verify_pack_container(pack: bytes, digest: bytes) -> None:
    def require(ok: bool, message: str) -> None:
        if not ok:
            raise ValueError(message)

    require(len(digest) == 32 and hashlib.sha256(pack).digest() == digest, 'VPU firmware digest mismatch')
    require(
        pack[:8] == GVFWPK_MAGIC
        and PAGE_4K <= len(pack) <= MAX_PACK_BYTES
        and (len(pack) % PAGE_4K) == 0,
        'Invalid GVFWPK1 firmware container',
    )
    require(struct.unpack_from('<I', pack, 8)[0] == len(pack), 'GVFWPK1 container length mismatch')
    require(struct.unpack_from('<I', pack, 12)[0] == 1, 'Unsupported GVFWPK1 format version')
    require(struct.unpack_from('<I', pack, 20)[0] == 9, 'GVFWPK1 PAS ID must be 9 (Iris VPU)')

    hdr_hasher = hashlib.sha256()
    hdr_hasher.update(pack[0:144])
    hdr_hasher.update(pack[176:PAGE_4K])
    require(hdr_hasher.digest() == pack[144:176], 'GVFWPK1 header_sha256 mismatch')
    require(hashlib.sha256(pack[PAGE_4K:]).digest() == pack[112:144], 'GVFWPK1 payload_sha256 mismatch')


def append_pack(kernel: bytes, pack: bytes, digest: bytes, required: bool = True) -> tuple:
    """Embed a verified GVFWPK1 pack into an ARM64 Mach-O kernel as `__VPU_FW`."""
    def require(ok: bool, message: str) -> None:
        if not ok:
            raise ValueError(message)

    _verify_pack_container(pack, digest)
    require(len(kernel) >= 32, 'Truncated kernel')
    magic, cpu, subtype, kind, count, size, _, _ = struct.unpack_from('<8I', kernel)
    require((magic, cpu, subtype, kind) == (0xFEEDFACF, 0x100000C, 0, 2), 'Expected ARM64 Mach-O executable')
    require(0 < count < 128 and size <= len(kernel) - 32, 'Invalid Mach-O load commands')

    if required:
        has_digest = digest in kernel or (digest[:16] in kernel and digest[16:] in kernel)
        require(has_digest, 'Kernel does not contain the matching VPU firmware pack digest pin')
        require(
            b'GIULIA IRIS VPU:' in kernel,
            'Kernel does not contain the Giulia Iris VPU PAS runtime markers',
        )

    end = 32 + size
    require(end + 72 <= len(kernel) and not any(kernel[end:end + 72]), 'No zero header space for __VPU_FW segment')

    at = 32
    segments = []
    first_data = len(kernel)
    for _ in range(count):
        require(at + 8 <= end, 'Truncated load command')
        command, length = struct.unpack_from('<II', kernel, at)
        require(length >= 8 and (length % 8) == 0 and length <= end - at, 'Invalid load command')
        if command == 0x1D:
            raise ValueError('Signed kernel must not be modified')
        if command == 0x19:
            require(length >= 72, 'Truncated LC_SEGMENT_64')
            _, _, name, va, vm, off, amount, _maxp, _initp, sections, _flags = struct.unpack_from(
                '<II16sQQQQiiII', kernel, at
            )
            require(name.rstrip(b'\0') != SEGMENT_NAME, '__VPU_FW segment already present')
            require(length == 72 + 80 * sections, 'Invalid section table')
            require(off <= len(kernel) and amount <= len(kernel) - off, 'Segment file bounds invalid')
            if vm:
                require(amount <= vm and va <= (1 << 64) - vm, 'Segment virtual bounds invalid')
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

    require(at == end and bool(segments) and end + 72 <= first_data, 'Header padding overlaps a section')

    align16k = lambda n: (n + (PAGE_16K - 1)) & ~(PAGE_16K - 1)
    va = align16k(max(stop for _, stop in segments))
    offset = align16k(len(kernel))
    vm = align16k(len(pack))
    lowest_va = min(start for start, _ in segments) & ~0x1FFFFFF
    require(
        va + vm < (1 << 64) and (va + vm - lowest_va) <= LOADER_WINDOW_BYTES,
        'VPU firmware exceeds the bounded loader image window',
    )

    output = bytearray(kernel)
    output[end:end + 72] = struct.pack(
        '<II16sQQQQiiII', 0x19, 72, SEGMENT_NAME, va, vm, offset, len(pack), 1, 1, 0, 0
    )
    struct.pack_into('<II', output, 16, count + 1, size + 72)
    output.extend(bytes(offset - len(output)))
    output.extend(pack)

    info = {
        'segment': SEGMENT_NAME.decode('ascii'),
        'virtual_address': hex(va),
        'virtual_bytes': vm,
        'file_offset': offset,
        'bytes': len(pack),
        'sha256': digest.hex(),
    }
    return bytes(output), info


def inspect_embedded(kernel: bytes) -> dict:
    """Locate and verify an embedded `__VPU_FW` segment inside an ARM64 Mach-O image."""
    if len(kernel) < 32:
        raise ValueError('Truncated kernel')
    magic, cpu, subtype, kind, count, size, _, _ = struct.unpack_from('<8I', kernel)
    if (magic, cpu, subtype, kind) != (0xFEEDFACF, 0x100000C, 0, 2):
        raise ValueError('Expected ARM64 Mach-O executable')
    if not (0 < count < 128) or size > len(kernel) - 32:
        raise ValueError('Invalid Mach-O load commands')

    end = 32 + size
    at = 32
    found = None
    for _ in range(count):
        command, length = struct.unpack_from('<II', kernel, at)
        if command == 0x19 and length >= 72:
            _, _, name, va, vm, off, amount, maxp, initp, sections, flags = struct.unpack_from(
                '<II16sQQQQiiII', kernel, at
            )
            if name.rstrip(b'\0') == SEGMENT_NAME:
                if found is not None:
                    raise ValueError('Duplicate __VPU_FW segments found')
                if sections != 0 or maxp != 1 or initp != 1 or flags != 0:
                    raise ValueError('Unexpected __VPU_FW segment protection or section count')
                if off > len(kernel) or amount > len(kernel) - off:
                    raise ValueError('__VPU_FW file slice out of bounds')
                pack = kernel[off:off + amount]
                digest = hashlib.sha256(pack).digest()
                _verify_pack_container(pack, digest)
                found = {
                    'segment': SEGMENT_NAME.decode('ascii'),
                    'virtual_address': hex(va),
                    'virtual_bytes': vm,
                    'file_offset': off,
                    'bytes': amount,
                    'sha256': digest.hex(),
                    'pas_id': struct.unpack_from('<I', pack, 20)[0],
                    'carveout_phys': hex(struct.unpack_from('<Q', pack, 24)[0]),
                    'carveout_bytes': struct.unpack_from('<I', pack, 32)[0],
                }
        at += length

    if found is None:
        raise ValueError('No __VPU_FW segment present in Mach-O image')
    return found


def _load_digest_from_pin(pin_path: Path) -> bytes:
    pin = pin_path.read_text(encoding='utf-8')
    raw = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})u?\b', pin))
    if len(raw) != 32:
        raise ValueError(f'Pin header {pin_path} did not yield 32 SHA-256 bytes (got {len(raw)})')
    return raw


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, help='Input ARM64 Mach-O kernel')
    p.add_argument('--pack', type=Path, help='Verified GVFWPK1 .pack file')
    p.add_argument('--out', type=Path, help='Output ARM64 Mach-O kernel path')
    p.add_argument('--pin-header', type=Path, help='Optional C pin header containing 32-byte pack SHA-256')
    p.add_argument('--digest', default='', help='Optional 64-hex-char SHA-256 pin for the pack')
    p.add_argument('--skip-kernel-markers', action='store_true', help='Skip compiled kernel marker/digest check')
    p.add_argument('--no-metadata', action='store_true', help='Do not require/write sibling .json handoff metadata')
    p.add_argument('--verify', type=Path, help='Verify an existing embedded __VPU_FW Mach-O image')
    a = p.parse_args()

    if a.verify:
        info = inspect_embedded(a.verify.read_bytes())
        print(json.dumps(info, indent=2))
        return 0

    if not a.kernel or not a.pack or not a.out:
        p.error('--kernel, --pack, and --out are required unless --verify is used')
    if a.out.exists() or (not a.no_metadata and a.out.with_suffix('.json').exists()):
        p.error('Output already exists')

    kernel = a.kernel.read_bytes()
    pack = a.pack.read_bytes()

    metadata = None
    if not a.no_metadata:
        meta_path = a.kernel.with_suffix('.json')
        if not meta_path.exists():
            p.error(f'Kernel handoff metadata missing: {meta_path} (or pass --no-metadata)')
        metadata = json.loads(meta_path.read_text(encoding='utf-8'))
        if metadata.get('output_sha256') != hashlib.sha256(kernel).hexdigest() or metadata.get('boot_args_bytes') != 736:
            p.error('Kernel handoff metadata mismatch')

    if a.pin_header:
        digest = _load_digest_from_pin(a.pin_header)
    elif a.digest:
        digest = bytes.fromhex(a.digest)
    else:
        digest = hashlib.sha256(pack).digest()

    output, firmware = append_pack(kernel, pack, digest, required=not a.skip_kernel_markers)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(output)
    out_sha = hashlib.sha256(output).hexdigest()

    if metadata is not None:
        metadata.update(
            pre_vpu_firmware_sha256=metadata['output_sha256'],
            output_sha256=out_sha,
            vpu_firmware=firmware,
            vpu_runtime_included=True,
            hardware_verified=False,
        )
        a.out.with_suffix('.json').write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf-8', newline='\n')

    print(json.dumps({'output': str(a.out), 'sha256': out_sha, 'firmware': firmware}, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
