#!/usr/bin/env python3
"""Build a deterministic SM8650 Ace 5 (giulia) MPSS GMFWPK1 firmware pack.

Reads either a raw Qualcomm FAT16/FAT32 `modem_a.img` (`NON-HLOS.bin`) image
via `--modem-img` OR an extracted read-only `mpss/` directory via `--mpss-dir`,
validates `modem_dtb.mdt` (PAS 38 inside [0x9b000000..0x9b080000)) and
`modem.mdt` (PAS 4 inside [0x8bc00000..0x9b000000)) ELF32 segments, checks
PT_LOAD bounds and SHA-256 digests, builds a deterministic GMFWPK1 pack
matching `ios16/modem/giulia_modem_mpss_pas.h`, and emits `firmware.pack.json`.

Strictly read-only on all input images/directories. Zero LUN 5 access.
Never loads, authenticates, or executes firmware.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

MAGIC = b'GMFWPK1\0'
PAGE = 4096
MAX_SEGMENTS = 100
MAX_PACK_BYTES = 256 * 1024 * 1024
MAX_FILE_BYTES = 128 * 1024 * 1024
MAX_BUNDLE_BYTES = 240 * 1024 * 1024

ELF32 = struct.Struct('<16sHHIIIIIHHHHHH')
PHDR32 = struct.Struct('<8I')
PT_LOAD = 1
QCOM_MDT_TYPE_MASK = 0x07000000
QCOM_MDT_TYPE_HASH = 0x02000000
QCOM_MDT_RELOCATABLE = 0x08000000

IMAGE_SPECS = (
    {
        'path': 'modem_dtb.mdt',
        'pas_id': 38,
        'base': 0x9B000000,
        'bytes': 0x00080000,   # q6_mpss_dtb_region@9b000000 (512 KiB)
        'elf_machine': 1,
    },
    {
        'path': 'modem.mdt',
        'pas_id': 4,
        'base': 0x8BC00000,
        'bytes': 0x0F400000,   # mpss_region@8bc00000 (244 MiB)
        'elf_machine': 164,    # EM_QDSP6
    },
)

VERSION_TAG_RE = re.compile(
    rb'(QC_IMAGE_VERSION_STRING|OEM_IMAGE_VERSION_STRING|IMAGE_VARIANT_STRING)=([A-Za-z0-9._+-]{1,128})'
)


def _align_page(n):
    return (n + PAGE - 1) // PAGE * PAGE


class _FatImageReader:
    """Minimal strictly read-only FAT16/FAT32 `/image/` reader (stdlib only)."""

    def __init__(self, image_path):
        self.path = Path(image_path).resolve()
        if not self.path.is_file():
            raise ValueError(f'Modem image does not exist: {image_path}')
        self.size = self.path.stat().st_size
        if self.size < 4096:
            raise ValueError(f'Modem image too small: {self.size} B')
        self._fp = self.path.open('rb')
        bpb = self._fp.read(512)
        if len(bpb) < 512 or bpb[510:512] != b'\x55\xaa':
            self.close()
            raise ValueError('Missing FAT boot signature (0x55aa) in modem image')
        self.bps = struct.unpack_from('<H', bpb, 11)[0]
        self.spc = bpb[13]
        self.resv = struct.unpack_from('<H', bpb, 14)[0]
        self.nfats = bpb[16]
        self.rootent = struct.unpack_from('<H', bpb, 17)[0]
        spf16 = struct.unpack_from('<H', bpb, 22)[0]
        spf32 = struct.unpack_from('<I', bpb, 36)[0]
        if self.bps not in (512, 1024, 2048, 4096) or self.spc == 0 or (self.spc & (self.spc - 1)) != 0 or self.nfats == 0:
            self.close()
            raise ValueError('Invalid FAT BPB geometry in modem image')
        self.is_fat32 = (spf16 == 0 and self.rootent == 0 and spf32 != 0)
        self.spf = spf32 if self.is_fat32 else spf16
        if self.spf == 0:
            self.close()
            raise ValueError('Invalid FAT sectors-per-FAT=0')
        self.fat_off = self.resv * self.bps
        fat_bytes = self.spf * self.bps
        if self.fat_off + self.nfats * fat_bytes > self.size:
            self.close()
            raise ValueError('FAT table exceeds image bounds')
        self._fp.seek(self.fat_off)
        fat_raw = self._fp.read(fat_bytes)
        if self.is_fat32:
            self.fat = [v & 0x0FFFFFFF for v in struct.unpack_from(f'<{len(fat_raw) // 4}I', fat_raw)]
            self.eoc = 0x0FFFFFF8
            self.data_off = self.fat_off + self.nfats * fat_bytes
            root_cluster = struct.unpack_from('<I', bpb, 44)[0]
            root_raw = self._read_chain(root_cluster)
        else:
            self.fat = struct.unpack_from(f'<{len(fat_raw) // 2}H', fat_raw)
            self.eoc = 0xFFF8
            root_off = self.fat_off + self.nfats * fat_bytes
            root_bytes = self.rootent * 32
            self.data_off = root_off + ((root_bytes + self.bps - 1) // self.bps) * self.bps
            if self.data_off > self.size:
                self.close()
                raise ValueError('FAT16 root directory exceeds image bounds')
            self._fp.seek(root_off)
            root_raw = self._fp.read(root_bytes)

        root_entries = self._parse_dir(root_raw)
        if 'image' not in root_entries or not (root_entries['image'][1] & 0x10):
            self.close()
            raise ValueError('FAT image does not contain /image directory')
        img_cluster = root_entries['image'][2]
        self.files = self._parse_dir(self._read_chain(img_cluster))

    def close(self):
        if getattr(self, '_fp', None) is not None:
            self._fp.close()
            self._fp = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def _read_chain(self, start_cluster, size=None):
        if start_cluster < 2:
            return b''
        out = bytearray()
        c = start_cluster
        cluster_bytes = self.spc * self.bps
        seen = 0
        max_clusters = len(self.fat)
        while 2 <= c < self.eoc:
            seen += 1
            if seen > max_clusters or c >= len(self.fat):
                raise ValueError(f'Corrupt/cyclic FAT cluster chain at cluster {c}')
            off = self.data_off + (c - 2) * cluster_bytes
            if off + cluster_bytes > self.size:
                raise ValueError(f'FAT cluster {c} escapes image bounds')
            self._fp.seek(off)
            out.extend(self._fp.read(cluster_bytes))
            if size is not None and len(out) >= size:
                return bytes(out[:size])
            c = self.fat[c]
        if size is not None and len(out) < size:
            raise ValueError('Truncated FAT cluster chain')
        return bytes(out if size is None else out[:size])

    @staticmethod
    def _parse_dir(raw):
        entries = {}
        lfn_parts = []
        for off in range(0, len(raw), 32):
            e = raw[off:off + 32]
            if len(e) < 32 or e[0] == 0:
                break
            if e[0] == 0xE5:
                lfn_parts.clear()
                continue
            attr = e[11]
            if attr == 0x0F:
                seq = e[0] & 0x3F
                chars = e[1:11] + e[14:26] + e[28:32]
                txt = chars.decode('utf-16-le', 'ignore').split('\x00', 1)[0]
                lfn_parts.append((seq, txt))
                continue
            if attr & 0x08:
                lfn_parts.clear()
                continue
            if lfn_parts:
                lfn_parts.sort()
                name = ''.join(t for _, t in lfn_parts)
                lfn_parts.clear()
            else:
                stem = e[0:8].decode('ascii', 'ignore').rstrip()
                ext = e[8:11].decode('ascii', 'ignore').rstrip()
                name = f'{stem}.{ext}' if ext else stem
            cl_hi = struct.unpack_from('<H', e, 20)[0]
            cl_lo = struct.unpack_from('<H', e, 26)[0]
            cluster = (cl_hi << 16) | cl_lo
            size = struct.unpack_from('<I', e, 28)[0]
            entries[name.lower()] = (name, attr, cluster, size)
        return entries

    def exists(self, name):
        entry = self.files.get(name.lower())
        return entry is not None and not (entry[1] & 0x10)

    def read_file(self, name, *, max_bytes=MAX_FILE_BYTES):
        entry = self.files.get(name.lower())
        if entry is None or (entry[1] & 0x10):
            raise ValueError(f'Missing firmware file in FAT /image: {name}')
        _orig, _attr, cluster, size = entry
        if size <= 0 or size > max_bytes:
            raise ValueError(f'Invalid firmware file size ({size} B): {name}')
        data = self._read_chain(cluster, size)
        if len(data) != size:
            raise ValueError(f'Short read for {name}: {len(data)} != {size}')
        return data, hashlib.sha256(data).hexdigest()

    def list_jsn(self):
        return sorted(
            orig for low, (orig, attr, _cl, _sz) in self.files.items()
            if low.endswith('.jsn') and not (attr & 0x10)
        )


class _DirReader:
    """Strictly read-only regular-file directory reader with symlink guard."""

    def __init__(self, dir_path):
        root = Path(dir_path)
        if not root.is_dir():
            raise ValueError(f'MPSS firmware directory does not exist: {dir_path}')
        self.root = root.resolve()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return None

    def _safe_path(self, name):
        path = self.root / name
        if path.is_symlink() or path.resolve().parent != self.root:
            raise ValueError(f'Firmware file escapes directory or is a symlink: {name}')
        return path

    def exists(self, name):
        path = self.root / name
        if not path.exists() and not path.is_symlink():
            return False
        return self._safe_path(name).is_file()

    def read_file(self, name, *, max_bytes=MAX_FILE_BYTES):
        path = self._safe_path(name)
        if not path.is_file():
            raise ValueError(f'Missing firmware file: {name}')
        size = path.stat().st_size
        if size <= 0 or size > max_bytes:
            raise ValueError(f'Invalid firmware file size ({size} B): {name}')
        data = path.read_bytes()
        if len(data) != size:
            raise ValueError(f'Firmware file size changed while reading: {name}')
        return data, hashlib.sha256(data).hexdigest()

    def list_jsn(self):
        names = []
        for entry in sorted(self.root.iterdir(), key=lambda p: p.name):
            if entry.name.endswith('.jsn'):
                self._safe_path(entry.name)
                if entry.is_file():
                    names.append(entry.name)
        return names


def _parse_and_validate_mdt(name, data, spec):
    """Validate compact split-ELF MDT matching giulia_modem_mpss_pas.h:gmmp_validate_pack()."""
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
        if (flags & QCOM_MDT_RELOCATABLE) == 0:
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


def _assemble_gmfwpk1(parsed_images, payloads):
    total_segs = sum(len(im['segments']) for im in parsed_images)
    if not 2 <= total_segs <= MAX_SEGMENTS:
        raise ValueError(f'Segment count {total_segs} outside [2..{MAX_SEGMENTS}]')
    output = bytearray(PAGE)
    output[:8] = MAGIC
    struct.pack_into('<6I', output, 8, 0, 2, total_segs, 1, 64, 192)

    def append_blob(data):
        off = len(output)
        padded = _align_page(off + len(data))
        if padded > MAX_PACK_BYTES:
            raise ValueError(f'GMFWPK1 package exceeds {MAX_PACK_BYTES} B capacity')
        output.extend(data)
        output.extend(bytes((-len(output)) % PAGE))
        return off

    seg_cursor = 0
    image_offsets = []
    for img_idx, im in enumerate(parsed_images):
        meta_off = append_blob(payloads[im['path']])
        first_seg = seg_cursor
        load_min = im['load_min']
        for seg in im['segments']:
            rel_off = seg['physical'] - load_min
            if seg['file_bytes'] > 0:
                data_off = append_blob(payloads[seg['path']])
            else:
                data_off = 0
            struct.pack_into(
                '<8I', output, 192 + seg_cursor * 32,
                img_idx, seg['index'], rel_off, seg['bytes'],
                data_off, seg['file_bytes'], seg['flags'], 0,
            )
            seg_cursor += 1
        struct.pack_into(
            '<10I', output, 64 + img_idx * 64,
            im['pas_id'], im['base'], im['bytes'],
            meta_off, im['metadata_bytes'],
            first_seg, len(im['segments']),
            im['load_bytes'], im['entry'], 1,
        )
        image_offsets.append((meta_off, first_seg))
    struct.pack_into('<I', output, 8, len(output))
    return bytes(output), image_offsets


def pin_header(pack):
    digest = hashlib.sha256(pack).digest()
    return (
        '/* SPDX-License-Identifier: BSD-2-Clause-Patent */\n'
        '/* Generated by build-ace5-mpss-pack.py; no firmware bytes. */\n'
        '#ifndef GIULIA_MODEM_FIRMWARE_PIN_H\n'
        '#define GIULIA_MODEM_FIRMWARE_PIN_H\n'
        f'#define GM_FIRMWARE_PACK_BYTES {len(pack)}u\n'
        'static const unsigned char gm_firmware_pack_sha256[32] = {\n    '
        + ','.join(f'0x{b:02x}' for b in digest)
        + '\n};\n#endif\n'
    )


def build_ace5_mpss_pack(*, modem_img=None, mpss_dir=None, expected_sha256=None):
    """Validate Ace 5 SM8650 MPSS firmware (PAS 38 + PAS 4) and build GMFWPK1."""
    if bool(modem_img) == bool(mpss_dir):
        raise ValueError('Specify exactly one of modem_img or mpss_dir')
    reader = _FatImageReader(modem_img) if modem_img is not None else _DirReader(mpss_dir)
    source_name = Path(modem_img).name if modem_img is not None else Path(mpss_dir).resolve().name
    source_kind = 'fat-modem-img' if modem_img is not None else 'directory'

    with reader:
        parsed_images = []
        payloads = {}
        file_records = []
        total_file_bytes = 0
        version_strings = {}

        for spec in IMAGE_SPECS:
            mdt_name = spec['path']
            data, digest = reader.read_file(mdt_name)
            info = _parse_and_validate_mdt(mdt_name, data, spec)
            parsed_images.append(info)
            payloads[mdt_name] = data
            file_records.append({'path': mdt_name, 'bytes': len(data), 'sha256': digest})
            total_file_bytes += len(data)

            for seg in info['segments']:
                if seg['file_bytes'] == 0:
                    continue
                seg_name = seg['path']
                seg_data, seg_digest = reader.read_file(seg_name)
                if len(seg_data) != seg['file_bytes']:
                    raise ValueError(
                        f'PT_LOAD payload size mismatch for {seg_name}: '
                        f'file={len(seg_data)} != p_filesz={seg["file_bytes"]}'
                    )
                if len(seg_data) <= 4 * 1024 * 1024:
                    _scan_version_strings(seg_data, version_strings)
                payloads[seg_name] = seg_data
                file_records.append({'path': seg_name, 'bytes': len(seg_data), 'sha256': seg_digest})
                total_file_bytes += len(seg_data)
                if total_file_bytes > MAX_BUNDLE_BYTES:
                    raise ValueError(f'Total PAS firmware assets exceed {MAX_BUNDLE_BYTES} B limit')

        duplicates = []
        for info in parsed_images:
            stem = info['path'][:-4]
            mdt = payloads[info['path']]
            hdr_len = info['header_bytes']
            for dup_name, expected_slice in (
                (f'{stem}.b00', mdt[:hdr_len]),
                (f'{stem}.b{info["hash_index"]:02d}', mdt[hdr_len:]),
            ):
                if not reader.exists(dup_name):
                    continue
                dup_data, dup_digest = reader.read_file(dup_name)
                if dup_data != expected_slice:
                    raise ValueError(f'Split duplicate {dup_name} disagrees with compact {info["path"]}')
                duplicates.append({
                    'path': dup_name,
                    'bytes': len(dup_data),
                    'sha256': dup_digest,
                    'matches_mdt': True,
                })
        duplicates.sort(key=lambda item: item['path'])

        pd_sidecars = []
        for jsn_name in reader.list_jsn():
            if not jsn_name.lower().startswith('modem'):
                continue
            jdata, jdigest = reader.read_file(jsn_name, max_bytes=1024 * 1024)
            rec = {'path': jsn_name, 'bytes': len(jdata), 'sha256': jdigest}
            try:
                parsed = json.loads(jdata.decode('utf-8'))
                sr = parsed.get('sr_service')
                if isinstance(sr, dict):
                    if isinstance(sr.get('domain'), str):
                        rec['domain'] = sr['domain']
                    if isinstance(sr.get('subdomain'), str):
                        rec['subdomain'] = sr['subdomain']
            except (UnicodeDecodeError, json.JSONDecodeError):
                pass
            pd_sidecars.append(rec)

    pack, image_offsets = _assemble_gmfwpk1(parsed_images, payloads)
    pack_sha256 = hashlib.sha256(pack).hexdigest()
    if expected_sha256 is not None:
        norm = expected_sha256.strip().lower()
        if not re.fullmatch(r'[0-9a-f]{64}', norm):
            raise ValueError('Invalid --expected-sha256 format (expected 64 lowercase hex chars)')
        if pack_sha256 != norm:
            raise ValueError(f'Pack SHA-256 mismatch: actual={pack_sha256} expected={norm}')

    file_records.sort(key=lambda item: item['path'])
    manifest_images = []
    for idx, info in enumerate(parsed_images):
        meta_off, first_seg = image_offsets[idx]
        payload_files = sum(1 for s in info['segments'] if s['file_bytes'] > 0)
        bss_segments = sum(1 for s in info['segments'] if s['file_bytes'] == 0)
        payload_bytes = sum(s['file_bytes'] for s in info['segments'])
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
            'load_segments': len(info['segments']),
            'payload_files': payload_files,
            'bss_segments': bss_segments,
            'hash_segments': 1,
            'payload_bytes': payload_bytes,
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
        'format': 'GMFWPK1',
        'lun5_read_only_enforced': True,
        'source_kind': source_kind,
        'source_name': source_name,
        'image_version': dict(sorted(version_strings.items())),
        'package': {
            'format': 'GMFWPK1',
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
    src = parser.add_mutually_exclusive_group(required=True)
    src.add_argument('--modem-img', type=Path,
                     help='Local Ace 5 modem_a.img / NON-HLOS.bin FAT image (read-only)')
    src.add_argument('--mpss-dir', type=Path,
                     help='Local extracted Ace 5 MPSS firmware directory (read-only)')
    parser.add_argument('--out-pack', type=Path,
                        help='Output GMFWPK1 binary pack path')
    parser.add_argument('--out-manifest', type=Path,
                        help='Output firmware.pack.json manifest path')
    parser.add_argument('--pin-header', type=Path,
                        help='Optional C SHA-256 pin header output path')
    parser.add_argument('--expected-sha256', type=str,
                        help='Fail unless built GMFWPK1 SHA-256 matches this hex digest')
    parser.add_argument('--force', action='store_true',
                        help='Allow overwriting an existing different --out-pack')
    parser.add_argument('--check-only', action='store_true',
                        help='Validate and build in memory without writing output files')
    args = parser.parse_args(argv)

    pack, manifest = build_ace5_mpss_pack(
        modem_img=args.modem_img,
        mpss_dir=args.mpss_dir,
        expected_sha256=args.expected_sha256,
    )
    manifest_text = render_manifest_json(manifest)

    if not args.check_only:
        if args.out_pack is not None:
            if args.out_pack.exists() and not args.force and args.out_pack.read_bytes() != pack:
                raise ValueError('Refusing to overwrite a different existing GMFWPK1 pack (use --force)')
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
        f'Ace 5 MPSS GMFWPK1: {pkg["bytes"]} bytes, {pkg["input_file_count"]} PAS files, '
        f'{pkg["segment_count"]} PT_LOAD segments, SHA256 {pkg["sha256"]} ({qc_ver})'
    )
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
