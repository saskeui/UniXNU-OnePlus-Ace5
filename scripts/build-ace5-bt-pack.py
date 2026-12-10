#!/usr/bin/env python3
"""Build a deterministic SM8650 Ace 5 (giulia) WCN7850 GBFWPK1 Bluetooth firmware pack.

Reads a local Ace 5 Bluetooth firmware directory (e.g. pulled from
`/vendor/bt_firmware/image/`) strictly read-only, validates WCN7850 rampatch
(`hmtbtfw20.tlv`) and NVM (`hmtnv20.bin`, plus optional board-specific
`hmtnv20.b*`), computes SHA-256 digests and 243-byte EDL segment counts,
emits a 4096-byte-aligned `GBFWPK1` container matching
`ios16/bt/giulia_bt_firmware.h`, and writes `<out>.json`.

Vendor firmware bytes never enter source control.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

MAGIC = b'GBFWPK1\x00'
PACK_VERSION = 1
CHIP_WCN7850 = 0x40170200
HEADER_BYTES = 64
ENTRY_BYTES = 112
HEADER_PAGE = 4096
ASSET_ALIGN = 64
MAX_ASSETS = 32
MAX_PACK_BYTES = 2 * 1024 * 1024
MAX_ASSET_BYTES = 1024 * 1024
EDL_MAX_PAYLOAD = 243

KIND_RAMPATCH = 1
KIND_NVM = 2

TAG_BD_ADDR = 2
TAG_HCI = 17
TAG_DEEP_SLEEP = 27

NAME_RE = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,62}$')


def _align(value, boundary):
    return (value + boundary - 1) // boundary * boundary


def _validate_name(name):
    if not NAME_RE.match(name) or '..' in name:
        raise ValueError(f'Invalid firmware asset name: {name!r}')


def _read_regular(root, name, *, max_bytes=MAX_ASSET_BYTES):
    _validate_name(name)
    path = root / name
    if path.is_symlink() or path.resolve().parent != root.resolve():
        raise ValueError(f'Firmware file escapes directory or is a symlink: {name}')
    if not path.is_file():
        raise ValueError(f'Missing Bluetooth firmware file: {name}')
    size = path.stat().st_size
    if size <= 0 or size > max_bytes:
        raise ValueError(f'Invalid Bluetooth firmware file size ({size} B): {name}')
    data = path.read_bytes()
    if len(data) != size:
        raise ValueError(f'File size changed while reading: {name}')
    return data


def validate_rampatch(name, data):
    """Validate WCN7850 TLV (type 1) or ELF rampatch matching giulia_bt_hci_qca.h."""
    if len(data) < 7:
        raise ValueError(f'Truncated rampatch {name}: {len(data)} bytes')
    if data[:4] == b'\x7fELF':
        return {
            'format': 'elf',
            'tlv_type': 3,
            'download_mode': 3,
            'edl_segments': (len(data) + EDL_MAX_PAYLOAD - 1) // EDL_MAX_PAYLOAD,
        }
    if len(data) < 28:
        raise ValueError(f'Truncated TLV rampatch {name}: {len(data)} bytes')
    type_len = struct.unpack_from('<I', data, 0)[0]
    tlv_type = type_len & 0xff
    tlv_len = type_len >> 8
    if tlv_type != 1:
        raise ValueError(f'Expected TLV type 1 in {name}, got {tlv_type}')
    if tlv_len > len(data) - 4:
        raise ValueError(f'TLV length {tlv_len} exceeds file payload {len(data) - 4} in {name}')
    total_size, data_length = struct.unpack_from('<II', data, 4)
    fmt_ver, sig_alg, dl_mode, _rsv1, prod_id, rom_build, patch_ver, _rsv2, entry = (
        struct.unpack_from('<BBBBHHHHI', data, 12)
    )
    if dl_mode > 3:
        raise ValueError(f'Invalid download_mode {dl_mode} in {name}')
    if data_length > total_size or total_size > len(data):
        raise ValueError(
            f'Invalid TLV bounds in {name}: data_length={data_length} total_size={total_size} file={len(data)}'
        )
    return {
        'format': 'tlv',
        'tlv_type': tlv_type,
        'tlv_len': tlv_len,
        'total_size': total_size,
        'data_length': data_length,
        'format_version': fmt_ver,
        'signature': sig_alg,
        'download_mode': dl_mode,
        'product_id': f'0x{prod_id:04x}',
        'rom_build': f'0x{rom_build:04x}',
        'patch_version': f'0x{patch_ver:04x}',
        'entry': f'0x{entry:08x}',
        'edl_segments': (len(data) + EDL_MAX_PAYLOAD - 1) // EDL_MAX_PAYLOAD,
    }


def validate_nvm(name, data):
    """Overflow-safe NVM TLV validator matching giulia_bt_hci_qca.h (CVE-2026-64573 safe)."""
    if len(data) < 4:
        raise ValueError(f'Truncated NVM {name}: {len(data)} bytes')
    hdr_off = 0
    type_len = struct.unpack_from('<I', data, 0)[0]
    tlv_type = type_len & 0xff
    body_len = type_len >> 8
    wrapped = False
    if tlv_type == 4:
        if len(data) < 8:
            raise ValueError(f'Truncated wrapped NVM {name}')
        wrapped = True
        hdr_off = 4
        type_len = struct.unpack_from('<I', data, hdr_off)[0]
        tlv_type = type_len & 0xff
        body_len = type_len >> 8
    if tlv_type != 2:
        raise ValueError(f'Expected NVM TLV type 2 in {name}, got {tlv_type}')
    data_off = hdr_off + 4
    if body_len > len(data) - data_off:
        raise ValueError(f'NVM body_len {body_len} exceeds file payload {len(data) - data_off} in {name}')

    idx = 0
    tag_count = 0
    has_bdaddr = False
    has_hci = False
    has_sleep = False
    hci_baud_code = None
    hci_ibs_enabled = None
    while idx < body_len:
        if body_len - idx < 12:
            raise ValueError(f'Truncated NVM tag header at offset {idx} in {name}')
        tag_id, tag_len = struct.unpack_from('<HH', data, data_off + idx)
        rem = body_len - idx - 12
        if tag_len > rem:
            raise ValueError(f'NVM tag {tag_id} length {tag_len} overflows remaining {rem} in {name}')
        tag_data = data[data_off + idx + 12 : data_off + idx + 12 + tag_len]
        if tag_id == TAG_BD_ADDR:
            if tag_len != 6:
                raise ValueError(f'NVM BD_ADDR tag length must be 6, got {tag_len} in {name}')
            has_bdaddr = True
        elif tag_id == TAG_HCI:
            if tag_len < 3:
                raise ValueError(f'NVM HCI tag length must be >=3, got {tag_len} in {name}')
            has_hci = True
            hci_ibs_enabled = bool(tag_data[0] & 0x80)
            hci_baud_code = tag_data[1]
        elif tag_id == TAG_DEEP_SLEEP:
            if tag_len < 1:
                raise ValueError(f'NVM DEEP_SLEEP tag length must be >=1, got {tag_len} in {name}')
            has_sleep = True
        tag_count += 1
        idx += 12 + tag_len

    return {
        'format': 'nvm-tlv',
        'wrapped': wrapped,
        'tlv_type': tlv_type,
        'body_len': body_len,
        'tag_count': tag_count,
        'has_bdaddr': has_bdaddr,
        'has_hci_tag': has_hci,
        'hci_baud_code': f'0x{hci_baud_code:02x}' if hci_baud_code is not None else None,
        'hci_ibs_enabled': hci_ibs_enabled,
        'has_deep_sleep_tag': has_sleep,
        'edl_segments': (len(data) + EDL_MAX_PAYLOAD - 1) // EDL_MAX_PAYLOAD,
    }


def build_pack_from_assets(assets, *, version_string=None):
    """Build deterministic GBFWPK1 container bytes and metadata dictionary.

    assets: list of (name, kind, data_bytes, summary_dict).
    """
    if not 1 <= len(assets) <= MAX_ASSETS:
        raise ValueError(f'Asset count must be 1..{MAX_ASSETS}, got {len(assets)}')
    seen = set()
    for name, kind, data, _summary in assets:
        _validate_name(name)
        if name in seen:
            raise ValueError(f'Duplicate asset name: {name}')
        seen.add(name)
        if kind not in (KIND_RAMPATCH, KIND_NVM):
            raise ValueError(f'Invalid asset kind {kind} for {name}')
        if not 1 <= len(data) <= MAX_ASSET_BYTES:
            raise ValueError(f'Invalid asset size {len(data)} for {name}')

    out = bytearray(HEADER_PAGE)
    records = []
    for index, (name, kind, data, summary) in enumerate(assets):
        offset = len(out)
        assert offset % ASSET_ALIGN == 0
        digest = hashlib.sha256(data).digest()
        entry_off = HEADER_BYTES + index * ENTRY_BYTES
        name_bytes = name.encode('ascii')
        out[entry_off : entry_off + len(name_bytes)] = name_bytes
        struct.pack_into('<II', out, entry_off + 64, offset, len(data))
        out[entry_off + 72 : entry_off + 104] = digest
        struct.pack_into('<II', out, entry_off + 104, kind, 0)
        out.extend(data)
        pad = _align(len(out), ASSET_ALIGN) - len(out)
        if pad:
            out.extend(bytes(pad))
        records.append({
            'name': name,
            'kind': 'rampatch' if kind == KIND_RAMPATCH else 'nvm',
            'kind_id': kind,
            'offset': offset,
            'size': len(data),
            'sha256': digest.hex(),
            'tlv': summary,
        })

    tail_pad = _align(len(out), HEADER_PAGE) - len(out)
    if tail_pad:
        out.extend(bytes(tail_pad))
    if len(out) > MAX_PACK_BYTES:
        raise ValueError(f'Pack size {len(out)} exceeds limit {MAX_PACK_BYTES}')

    out[:8] = MAGIC
    struct.pack_into(
        '<IIIIII',
        out,
        8,
        PACK_VERSION,
        CHIP_WCN7850,
        len(out),
        len(assets),
        HEADER_BYTES,
        ENTRY_BYTES,
    )
    body_digest = hashlib.sha256(out[HEADER_BYTES:]).digest()
    out[32:64] = body_digest
    pack_bytes = bytes(out)
    pack_sha256 = hashlib.sha256(pack_bytes).hexdigest()

    manifest = {
        'magic': 'GBFWPK1',
        'version': PACK_VERSION,
        'chip': 'WCN7850',
        'chip_soc_id': f'0x{CHIP_WCN7850:08x}',
        'pack_bytes': len(pack_bytes),
        'pack_sha256': pack_sha256,
        'body_sha256': body_digest.hex(),
        'asset_count': len(records),
        'version_string': version_string,
        'assets': records,
    }
    return pack_bytes, manifest


def build_pack_from_dir(bt_dir: Path, rampatch_name='hmtbtfw20.tlv',
                        nvm_name='hmtnv20.bin', extra_nvms=()):
    root = bt_dir.resolve()
    if not root.is_dir():
        raise ValueError(f'Bluetooth firmware directory not found: {root}')

    rampatch_data = _read_regular(root, rampatch_name)
    rampatch_summary = validate_rampatch(rampatch_name, rampatch_data)

    nvm_data = _read_regular(root, nvm_name)
    nvm_summary = validate_nvm(nvm_name, nvm_data)

    assets = [
        (rampatch_name, KIND_RAMPATCH, rampatch_data, rampatch_summary),
        (nvm_name, KIND_NVM, nvm_data, nvm_summary),
    ]
    for extra in extra_nvms:
        if extra == nvm_name:
            continue
        ed = _read_regular(root, extra)
        es = validate_nvm(extra, ed)
        assets.append((extra, KIND_NVM, ed, es))

    version_string = None
    ver_path = root / (Path(rampatch_name).stem + '.ver')
    if ver_path.is_file() and not ver_path.is_symlink() and ver_path.stat().st_size <= 256:
        raw = ver_path.read_text(encoding='ascii', errors='replace').strip()
        if raw:
            version_string = raw

    return build_pack_from_assets(assets, version_string=version_string)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bt-dir', type=Path, required=True,
                   help='Directory containing hmtbtfw20.tlv and hmtnv20.bin')
    p.add_argument('--out', type=Path, required=True,
                   help='Output GBFWPK1 pack path (also writes <out>.json)')
    p.add_argument('--rampatch', default='hmtbtfw20.tlv')
    p.add_argument('--nvm', default='hmtnv20.bin')
    p.add_argument('--extra-nvm', action='append', default=[],
                   help='Optional additional board-specific hmtnv20.b* files')
    p.add_argument('--force', action='store_true',
                   help='Overwrite existing output pack/manifest')
    a = p.parse_args()

    pack, manifest = build_pack_from_dir(
        a.bt_dir, rampatch_name=a.rampatch, nvm_name=a.nvm, extra_nvms=a.extra_nvm
    )
    manifest_path = Path(str(a.out) + '.json')
    if not a.force:
        if a.out.exists() and a.out.read_bytes() != pack:
            raise ValueError(f'Refusing to overwrite different pack: {a.out}')
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(pack)
    manifest_path.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8', newline='\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    main()
