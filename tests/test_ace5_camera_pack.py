"""Unit tests for SM8650 Titan 880 Camera ICP PAS 33 pack builder (GCFWPK1).

Covers:
1. Synthetic ELF32 Xtensa .mbn tests: PT_NULL empty markers, ordered BSS-container
   + TCM file overlay, 4 MiB BSS, tamper detection, and malformed ELF rejections
   (file/file overlap, BSS clobbering file, bad machine, missing PF_RELOCATABLE,
   carveout overflow, missing/duplicate hash segment).
2. Optional real end-to-end test against stock Ace 5 `CAMERA_ICP.mbn` (and
   companion `evass.mbn` CVP audit) when present locally.
"""
import importlib.util
import os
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


cam_pack = _load_module('build_ace5_camera_pack', 'build-ace5-camera-pack.py')

STOCK_CAM_CANDIDATES = (
    Path(os.environ.get('ACE5_STOCK_CAMERA_ICP_MBN', '')) if os.environ.get('ACE5_STOCK_CAMERA_ICP_MBN') else None,
    Path(r'E:\ace5-unixnu\stock\firmware\media\CAMERA_ICP.mbn'),
)
STOCK_CVP_CANDIDATES = (
    Path(os.environ.get('ACE5_STOCK_EVASS_MBN', '')) if os.environ.get('ACE5_STOCK_EVASS_MBN') else None,
    Path(r'E:\ace5-unixnu\stock\firmware\media\evass.mbn'),
)


def _find_first(candidates):
    for c in candidates:
        if c and c.is_file():
            return c
    return None


def _make_synthetic_camera_mbn(
    *,
    e_machine: int = 0x5E,
    relocatable: bool = True,
    bss_size: int = 0x400000,
    file_overlap: bool = False,
    bss_clobbers_file: bool = False,
    hash_count: int = 1,
) -> bytes:
    phnum = 6 + hash_count
    hdr_bytes = 52 + phnum * 32
    seg0_off = 0x1000
    seg0_len = 4096
    tcm_off = 0x2000
    tcm_len = 4096
    hash_off = 0x5000
    hash_len = 256
    buf = bytearray(hash_off + hash_len * max(hash_count, 1))

    cam_pack.ELF32.pack_into(
        buf, 0,
        b'\x7fELF\x01\x01\x01' + b'\x00' * 9,
        2, e_machine, 1, 0, 52, 0, 0, 52, 32, phnum, 0, 0, 0,
    )

    rel = cam_pack.PF_QCOM_RELOCATABLE if relocatable else 0
    tcm_pa = 0x00000800 if file_overlap else 0x001F0040
    phdrs = [
        (0, 0, 0, 0, hdr_bytes, 0, 0x07000000, 0),
        (1, seg0_off, 0, 0, seg0_len, seg0_len, rel | 5, 1),
        (0, 0, 0, 0, 0, 0, rel, 4),  # zero-size PT_NULL marker
        (1, 0, 0x1F0000, 0x1F0000, 0, 0x8000, rel | 6, 1),  # BSS TCM container
        (1, tcm_off, 0x04400000, tcm_pa, tcm_len, tcm_len, rel | 5, 1),  # TCM overlay
        (
            1, 0,
            0x0 if bss_clobbers_file else 0x200000,
            0x0 if bss_clobbers_file else 0x200000,
            0, bss_size, rel | 6, 1,
        ),
    ]
    for h_i in range(hash_count):
        phdrs.append((0, hash_off + h_i * hash_len, 0, 0, hash_len, hash_len, 0x02000000, 4096))

    for i, ph in enumerate(phdrs):
        cam_pack.PHDR32.pack_into(buf, 52 + i * 32, *ph)

    buf[seg0_off:seg0_off + seg0_len] = bytes((i * 7) & 0xFF for i in range(seg0_len))
    buf[tcm_off:tcm_off + tcm_len] = bytes((i * 13 + 3) & 0xFF for i in range(tcm_len))
    for h_i in range(hash_count):
        s = hash_off + h_i * hash_len
        buf[s:s + hash_len] = bytes((0xAA ^ i) & 0xFF for i in range(hash_len))

    return bytes(buf)


class TestAce5CameraPack(unittest.TestCase):
    def test_synthetic_build_verify_overlay_and_tamper(self):
        mbn = _make_synthetic_camera_mbn()
        pack1, meta1 = cam_pack.build_camera_pack(mbn)
        pack2, meta2 = cam_pack.build_camera_pack(mbn)
        self.assertEqual(pack1, pack2)
        self.assertEqual(meta1['pack_sha256'], meta2['pack_sha256'])
        self.assertEqual(meta1['pas_id'], 33)
        self.assertEqual(meta1['carveout_phys'], '0x9b300000')
        self.assertEqual(meta1['empty_markers'], [2])
        self.assertEqual(meta1['bss_overlay_pairs'], [[3, 4]])
        self.assertEqual(meta1['segment_count'], 4)

        verified = cam_pack.verify_camera_pack(pack1, expected_pack_sha256=meta1['pack_sha256'])
        self.assertEqual(verified['pack_bytes'], len(pack1))

        bad_payload = bytearray(pack1)
        bad_payload[8192 + 12] ^= 0x01
        with self.assertRaisesRegex(ValueError, 'payload_sha256'):
            cam_pack.verify_camera_pack(bytes(bad_payload))

        bad_hdr = bytearray(pack1)
        bad_hdr[76] ^= 0x01
        with self.assertRaisesRegex(ValueError, 'header_sha256'):
            cam_pack.verify_camera_pack(bytes(bad_hdr))

        pin_txt = cam_pack.format_pin_header(pack1)
        self.assertIn('GIULIA_CAMERA_ICP_FIRMWARE_PIN_H', pin_txt)
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / 'cam_pin.h'
            p.write_text(pin_txt, encoding='utf-8')
            self.assertIn('gicp_firmware_pack_sha256', p.read_text(encoding='utf-8'))

    def test_malformed_camera_mbn_rejections(self):
        with self.assertRaisesRegex(ValueError, 'EM_XTENSA'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(e_machine=0xA4))
        with self.assertRaisesRegex(ValueError, 'PF_RELOCATABLE'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(relocatable=False))
        with self.assertRaisesRegex(ValueError, 'exceeds carveout'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(bss_size=7 * 1024 * 1024))
        with self.assertRaisesRegex(ValueError, 'Overlapping file-backed'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(file_overlap=True))
        with self.assertRaisesRegex(ValueError, 'would clobber file-backed'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(bss_clobbers_file=True))
        with self.assertRaisesRegex(ValueError, 'hash segment'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(hash_count=0))
        with self.assertRaisesRegex(ValueError, 'hash segment'):
            cam_pack.build_camera_pack(_make_synthetic_camera_mbn(hash_count=2))

    def test_real_stock_ace5_camera_icp_and_evass_end_to_end(self):
        stock_cam = _find_first(STOCK_CAM_CANDIDATES)
        if stock_cam is None:
            self.skipTest('Local stock Ace 5 CAMERA_ICP.mbn not present on this host')

        stock_cvp = _find_first(STOCK_CVP_CANDIDATES)
        cvp_bytes = stock_cvp.read_bytes() if stock_cvp else b''

        pack, meta = cam_pack.build_camera_pack(
            stock_cam.read_bytes(),
            expected_mbn_sha256=cam_pack.STOCK_CAMERA_ICP_SHA256,
            cvp_mbn_data=cvp_bytes,
        )
        self.assertEqual(meta['mbn_bytes'], 594584)
        self.assertEqual(meta['pas_id'], 33)
        self.assertEqual(meta['carveout_phys'], '0x9b300000')
        self.assertEqual(meta['carveout_bytes'], 0x800000)
        self.assertEqual(meta['phdr_count'], 21)
        self.assertEqual(meta['hash_phdr_index'], 20)
        self.assertEqual(meta['mdt_bytes'], 5484)
        self.assertEqual(meta['segment_count'], 15)
        self.assertEqual(meta['empty_markers'], [10, 13, 15, 19])
        self.assertEqual(meta['bss_overlay_pairs'], [[12, 17], [12, 18]])
        self.assertEqual(meta['raw_span_bytes'], 0x700000)
        self.assertEqual(meta['headroom_bytes'], 0x100000)
        self.assertEqual(meta['total_file_bytes'], 584052)
        self.assertEqual(meta['total_bss_bytes'], 5936836)
        self.assertEqual(meta['pack_bytes'], 626688)

        verified = cam_pack.verify_camera_pack(pack, expected_pack_sha256=meta['pack_sha256'])
        self.assertEqual(verified['pack_sha256'], meta['pack_sha256'])

        if stock_cvp:
            cvp_meta = meta['cvp_companion_audit']
            self.assertEqual(cvp_meta['pas_id'], 26)
            self.assertEqual(cvp_meta['carveout_phys'], '0x9c300000')
            self.assertEqual(cvp_meta['mdt_bytes'], 5404)
            self.assertEqual(cvp_meta['segment_count'], 14)


if __name__ == '__main__':
    unittest.main()
