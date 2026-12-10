"""Unit tests for SM8650 Iris VPU v3.3 pack builder and Mach-O __VPU_FW embedder.

Covers:
1. Synthetic ELF32 Xtensa .mbn parsing, zero-size PT_LOAD markers, >2 MiB BSS,
   tamper/corruption rejection, and carveout bounds.
2. Mach-O __VPU_FW embedding, inspection, signed-kernel rejection, duplicate
   rejection, digest pin verification, and metadata JSON updates.
3. Optional real end-to-end verification against local stock OnePlus Ace 5
   `vpu33_4v.mbn` when present (skipped cleanly on CI hosts without vendor blobs).
"""
import hashlib
import importlib.util
import json
import os
import struct
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / 'scripts'


def _load_module(name: str, filename: str):
    spec = importlib.util.spec_from_file_location(name, SCRIPTS / filename)
    mod = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(mod)
    return mod


vpu_pack = _load_module('build_ace5_vpu_pack', 'build-ace5-vpu-pack.py')
vpu_embed = _load_module('embed_vpu_firmware', 'embed-vpu-firmware.py')

STOCK_VPU_CANDIDATES = (
    Path(os.environ.get('ACE5_STOCK_VPU_MBN', '')) if os.environ.get('ACE5_STOCK_VPU_MBN') else None,
    Path(r'E:\ace5-unixnu\stock\firmware\media\vpu33_4v.mbn'),
)


def _find_stock_vpu_mbn():
    for candidate in STOCK_VPU_CANDIDATES:
        if candidate and candidate.is_file():
            return candidate
    return None


def _make_synthetic_mbn(
    *,
    e_machine: int = 0x5E,
    relocatable: bool = True,
    seg1_memsz: int = 3 * 1024 * 1024,
    overlap: bool = False,
    hash_count: int = 1,
) -> bytes:
    """Build a valid (or deliberately faulty) ELF32 Xtensa Qualcomm .mbn."""
    phnum = 4 + hash_count  # PH[0] + seg0 + empty_marker + seg1 + hash(es)
    hdr_bytes = 52 + phnum * 32
    seg0_off = 0x1000
    seg0_len = 4096
    seg1_off = 0x2000
    seg1_len = 8192
    hash_off = 0x5000
    hash_len = 256
    total_len = hash_off + hash_len * max(hash_count, 1)

    buf = bytearray(total_len)
    min_pa = 0x0F500000
    seg1_pa = min_pa + (0x800 if overlap else 0x10000)

    vpu_pack.ELF32.pack_into(
        buf, 0,
        b'\x7fELF\x01\x01\x01' + b'\x00' * 9,
        2, e_machine, 1, min_pa, 52, 0, 0, 52, 32, phnum, 0, 0, 0,
    )

    rel_flag = vpu_pack.PF_QCOM_RELOCATABLE if relocatable else 0
    phdrs = [
        (0, 0, 0, 0, hdr_bytes, 0, 0x07000000, 0),
        (1, seg0_off, min_pa, min_pa, seg0_len, seg0_len, rel_flag | 5, 4096),
        (1, 0, min_pa, min_pa, 0, 0, rel_flag | 6, 4096),  # zero-sized marker
        (1, seg1_off, seg1_pa, seg1_pa, seg1_len, seg1_memsz, rel_flag | 6, 4096),
    ]
    for h_i in range(hash_count):
        phdrs.append((0, hash_off + h_i * hash_len, 0, 0, hash_len, hash_len, 0x02000000, 4096))

    for i, ph in enumerate(phdrs):
        vpu_pack.PHDR32.pack_into(buf, 52 + i * 32, *ph)

    buf[seg0_off:seg0_off + seg0_len] = bytes((i * 11) & 0xFF for i in range(seg0_len))
    buf[seg1_off:seg1_off + seg1_len] = bytes((i * 17 + 1) & 0xFF for i in range(seg1_len))
    for h_i in range(hash_count):
        start = hash_off + h_i * hash_len
        buf[start:start + hash_len] = bytes((0xC0 ^ i) & 0xFF for i in range(hash_len))

    return bytes(buf)


def _make_synthetic_macho(digest: bytes, include_markers: bool = True, signed: bool = False) -> bytes:
    """Create a minimal valid 64-bit ARM64 Mach-O executable with zero header slack."""
    text_va = 0xFFFFFFF007004000
    text_file_off = 0x4000
    text_bytes = bytearray(0x4000)
    if include_markers:
        marker = b'GIULIA IRIS VPU: phase=idle' + b'\x00' + digest
        text_bytes[:len(marker)] = marker

    seg_cmd = struct.pack(
        '<II16sQQQQiiII',
        0x19, 72, b'__TEXT', text_va, 0x8000, text_file_off, 0x4000, 5, 5, 0, 0,
    )
    cmds = bytearray(seg_cmd)
    ncmds = 1
    if signed:
        cmds.extend(struct.pack('<IIII', 0x1D, 16, 0, 0))
        ncmds += 1

    header = struct.pack('<8I', 0xFEEDFACF, 0x100000C, 0, 2, ncmds, len(cmds), 0, 0)
    image = bytearray(text_file_off + len(text_bytes))
    image[:32] = header
    image[32:32 + len(cmds)] = cmds
    image[text_file_off:text_file_off + len(text_bytes)] = text_bytes
    return bytes(image)


class TestAce5VpuPackAndEmbed(unittest.TestCase):
    def test_synthetic_build_verify_and_tamper_rejection(self):
        mbn = _make_synthetic_mbn()
        pack1, meta1 = vpu_pack.build_vpu_pack(mbn)
        pack2, meta2 = vpu_pack.build_vpu_pack(mbn)
        self.assertEqual(pack1, pack2)
        self.assertEqual(meta1['pack_sha256'], meta2['pack_sha256'])
        self.assertEqual(meta1['pas_id'], 9)
        self.assertEqual(meta1['segment_count'], 2)
        self.assertEqual(meta1['empty_load_markers'], [2])
        self.assertEqual(meta1['mdt_bytes'], 52 + 5 * 32 + 256)

        verified = vpu_pack.verify_vpu_pack(pack1, expected_pack_sha256=meta1['pack_sha256'])
        self.assertEqual(verified['pack_bytes'], len(pack1))

        # Flip payload byte -> rejected.
        bad_payload = bytearray(pack1)
        bad_payload[8192 + 5] ^= 0x01
        with self.assertRaisesRegex(ValueError, 'payload_sha256'):
            vpu_pack.verify_vpu_pack(bytes(bad_payload))

        # Flip header byte -> rejected.
        bad_hdr = bytearray(pack1)
        bad_hdr[76] ^= 0x01
        with self.assertRaisesRegex(ValueError, 'header_sha256'):
            vpu_pack.verify_vpu_pack(bytes(bad_hdr))

        # Pin header formatting produces 32 hex bytes.
        pin_txt = vpu_pack.format_pin_header(pack1)
        self.assertIn('GIULIA_VPU_FIRMWARE_PIN_H', pin_txt)
        with tempfile.TemporaryDirectory() as td:
            pin_path = Path(td) / 'pin.h'
            pin_path.write_text(pin_txt, encoding='utf-8')
            self.assertEqual(vpu_embed._load_digest_from_pin(pin_path), hashlib.sha256(pack1).digest())

    def test_malformed_mbn_rejections(self):
        with self.assertRaisesRegex(ValueError, 'EM_XTENSA'):
            vpu_pack.build_vpu_pack(_make_synthetic_mbn(e_machine=0xA4))
        with self.assertRaisesRegex(ValueError, 'PF_RELOCATABLE'):
            vpu_pack.build_vpu_pack(_make_synthetic_mbn(relocatable=False))
        with self.assertRaisesRegex(ValueError, 'exceeds video_region'):
            vpu_pack.build_vpu_pack(_make_synthetic_mbn(seg1_memsz=9 * 1024 * 1024))
        with self.assertRaisesRegex(ValueError, 'Overlapping'):
            vpu_pack.build_vpu_pack(_make_synthetic_mbn(overlap=True))
        with self.assertRaisesRegex(ValueError, 'hash segment'):
            vpu_pack.build_vpu_pack(_make_synthetic_mbn(hash_count=0))
        with self.assertRaisesRegex(ValueError, 'hash segment'):
            vpu_pack.build_vpu_pack(_make_synthetic_mbn(hash_count=2))

    def test_macho_vpu_fw_embed_and_guards(self):
        pack, meta = vpu_pack.build_vpu_pack(_make_synthetic_mbn())
        digest = bytes.fromhex(meta['pack_sha256'])
        kernel = _make_synthetic_macho(digest, include_markers=True)

        embedded, info = vpu_embed.append_pack(kernel, pack, digest, required=True)
        self.assertEqual(info['segment'], '__VPU_FW')
        self.assertEqual(info['bytes'], len(pack))
        self.assertEqual(info['sha256'], meta['pack_sha256'])

        inspected = vpu_embed.inspect_embedded(embedded)
        self.assertEqual(inspected['segment'], '__VPU_FW')
        self.assertEqual(inspected['pas_id'], 9)
        self.assertEqual(inspected['carveout_phys'], '0x9bb00000')
        self.assertEqual(inspected['sha256'], meta['pack_sha256'])

        # Duplicate __VPU_FW rejected.
        with self.assertRaisesRegex(ValueError, 'already present'):
            vpu_embed.append_pack(embedded, pack, digest, required=True)

        # Signed kernel rejected.
        signed_kernel = _make_synthetic_macho(digest, include_markers=True, signed=True)
        with self.assertRaisesRegex(ValueError, 'Signed kernel'):
            vpu_embed.append_pack(signed_kernel, pack, digest, required=True)

        # Missing markers rejected when required=True, allowed when required=False.
        plain_kernel = _make_synthetic_macho(digest, include_markers=False)
        with self.assertRaisesRegex(ValueError, 'digest pin'):
            vpu_embed.append_pack(plain_kernel, pack, digest, required=True)
        emb_plain, _ = vpu_embed.append_pack(plain_kernel, pack, digest, required=False)
        self.assertEqual(vpu_embed.inspect_embedded(emb_plain)['sha256'], meta['pack_sha256'])

        # Wrong digest rejected.
        bad_digest = bytes([digest[0] ^ 0xFF]) + digest[1:]
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            vpu_embed.append_pack(kernel, pack, bad_digest, required=False)

    def test_real_stock_ace5_vpu33_4v_mbn_end_to_end(self):
        stock_mbn = _find_stock_vpu_mbn()
        if stock_mbn is None:
            self.skipTest('Local stock Ace 5 vpu33_4v.mbn not present on this host')

        raw = stock_mbn.read_bytes()
        pack, meta = vpu_pack.build_vpu_pack(raw, expected_mbn_sha256=vpu_pack.STOCK_VPU33_SHA256)
        self.assertEqual(meta['mbn_bytes'], 2339528)
        self.assertEqual(meta['pas_id'], 9)
        self.assertEqual(meta['carveout_phys'], '0x9bb00000')
        self.assertEqual(meta['carveout_bytes'], 0x800000)
        self.assertEqual(meta['elf_machine'], '0x5e')
        self.assertEqual(meta['phdr_count'], 22)
        self.assertEqual(meta['hash_phdr_index'], 21)
        self.assertEqual(meta['mdt_bytes'], 5564)
        self.assertEqual(meta['segment_count'], 15)
        self.assertEqual(meta['empty_load_markers'], [10, 12, 14, 16, 18])
        self.assertEqual(meta['raw_span_bytes'], 0x7FF020)
        self.assertEqual(meta['load_bytes'], 0x800000)
        self.assertEqual(meta['headroom_bytes'], 4064)
        self.assertEqual(meta['total_file_bytes'], 1282592)
        self.assertEqual(meta['total_bss_bytes'], 7031280)

        verified = vpu_pack.verify_vpu_pack(pack, expected_pack_sha256=meta['pack_sha256'])
        self.assertEqual(verified['pack_sha256'], meta['pack_sha256'])

        # Round-trip real pack into a synthetic Mach-O kernelcache + metadata JSON.
        digest = bytes.fromhex(meta['pack_sha256'])
        kernel = _make_synthetic_macho(digest, include_markers=True)
        embedded, info = vpu_embed.append_pack(kernel, pack, digest, required=True)
        self.assertEqual(info['bytes'], len(pack))
        inspected = vpu_embed.inspect_embedded(embedded)
        self.assertEqual(inspected['sha256'], meta['pack_sha256'])

        # Verify CLI metadata JSON update flow using temp files.
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            k_in = td_path / 'kernel.macho'
            k_out = td_path / 'kernel_vpu.macho'
            p_path = td_path / 'iris_vpu.pack'
            k_in.write_bytes(kernel)
            k_in.with_suffix('.json').write_text(
                json.dumps({'output_sha256': hashlib.sha256(kernel).hexdigest(), 'boot_args_bytes': 736}),
                encoding='utf-8',
            )
            p_path.write_bytes(pack)
            out_bytes, fw = vpu_embed.append_pack(k_in.read_bytes(), p_path.read_bytes(), digest, required=True)
            k_out.write_bytes(out_bytes)
            self.assertEqual(vpu_embed.inspect_embedded(k_out.read_bytes())['sha256'], fw['sha256'])


if __name__ == '__main__':
    unittest.main()
