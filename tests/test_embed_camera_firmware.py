"""Unit tests for SM8650 Titan 880 Camera ICP v2.1 Mach-O __CAM_FW embedder.

Covers:
1. GCFWPK1 container validation (4096-byte alignment, <=16 MiB, magic, version,
   PAS 33, carveout 0x9b300000/0x800000, header & payload SHA-256, digest pin).
2. Mach-O __CAM_FW embedding & inspection: contiguous 32-byte digest pin AND
   LLVM 19+ 16-byte split constant-pool halves, runtime marker requirement,
   signed-kernel rejection, duplicate __CAM_FW rejection, overlap/header-slack
   guards, and multi-firmware coexistence alongside __VPU_FW.
3. CLI flow with `--pin-header`, `--digest`, `--verify`, and metadata JSON.
4. Optional end-to-end verification against local stock OnePlus Ace 5
   `CAMERA_ICP.mbn` (verifying deterministic pack size 626,688 B & pinned SHA-256).
"""
import hashlib
import importlib.util
import json
import os
import struct
import subprocess
import sys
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
cam_embed = _load_module('embed_camera_firmware', 'embed-camera-firmware.py')
vpu_pack = _load_module('build_ace5_vpu_pack', 'build-ace5-vpu-pack.py')
vpu_embed = _load_module('embed_vpu_firmware', 'embed-vpu-firmware.py')

EXPECTED_STOCK_CAM_PACK_BYTES = 626688
EXPECTED_STOCK_CAM_PACK_SHA256 = '56c440a8fdf48ddf7e9443bcfe54d5af4c34fa418f8c2f537400488958c0026a'

STOCK_CAM_CANDIDATES = (
    Path(os.environ.get('ACE5_STOCK_CAMERA_ICP_MBN', '')) if os.environ.get('ACE5_STOCK_CAMERA_ICP_MBN') else None,
    Path(r'E:\ace5-unixnu\stock\firmware\media\CAMERA_ICP.mbn'),
)


def _find_stock_cam_mbn():
    for candidate in STOCK_CAM_CANDIDATES:
        if candidate and candidate.is_file():
            return candidate
    return None


def _make_synthetic_camera_mbn() -> bytes:
    phnum = 7
    hdr_bytes = 52 + phnum * 32
    seg0_off = 0x1000
    seg0_len = 4096
    tcm_off = 0x2000
    tcm_len = 4096
    hash_off = 0x5000
    hash_len = 256
    buf = bytearray(hash_off + hash_len)

    cam_pack.ELF32.pack_into(
        buf, 0,
        b'\x7fELF\x01\x01\x01' + b'\x00' * 9,
        2, 0x5E, 1, 0, 52, 0, 0, 52, 32, phnum, 0, 0, 0,
    )
    rel = cam_pack.PF_QCOM_RELOCATABLE
    phdrs = [
        (0, 0, 0, 0, hdr_bytes, 0, 0x07000000, 0),
        (1, seg0_off, 0, 0, seg0_len, seg0_len, rel | 5, 1),
        (0, 0, 0, 0, 0, 0, rel, 4),
        (1, 0, 0x1F0000, 0x1F0000, 0, 0x8000, rel | 6, 1),
        (1, tcm_off, 0x04400000, 0x001F0040, tcm_len, tcm_len, rel | 5, 1),
        (1, 0, 0x200000, 0x200000, 0, 0x400000, rel | 6, 1),
        (0, hash_off, 0, 0, hash_len, hash_len, 0x02000000, 4096),
    ]
    for i, ph in enumerate(phdrs):
        cam_pack.PHDR32.pack_into(buf, 52 + i * 32, *ph)

    buf[seg0_off:seg0_off + seg0_len] = bytes((i * 7) & 0xFF for i in range(seg0_len))
    buf[tcm_off:tcm_off + tcm_len] = bytes((i * 13 + 3) & 0xFF for i in range(tcm_len))
    buf[hash_off:hash_off + hash_len] = bytes((0xAA ^ i) & 0xFF for i in range(hash_len))
    return bytes(buf)


def _make_synthetic_macho(
    digest: bytes,
    *,
    include_markers: bool = True,
    split_digest: bool = False,
    signed: bool = False,
    zero_slack: bool = True,
    extra_marker: bytes = b'',
) -> bytes:
    text_va = 0xFFFFFFF007004000
    text_file_off = 0x4000
    text_bytes = bytearray(0x4000)
    if include_markers:
        marker = b'GIULIA CAM ICP: phase=idle\x00' + extra_marker
        text_bytes[:len(marker)] = marker
        if split_digest:
            text_bytes[0x200:0x210] = digest[:16]
            text_bytes[0x580:0x590] = digest[16:]
        else:
            text_bytes[0x200:0x220] = digest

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
    if not zero_slack:
        image[32 + len(cmds)] = 0xFF
    image[text_file_off:text_file_off + len(text_bytes)] = text_bytes
    return bytes(image)


class TestEmbedCameraFirmware(unittest.TestCase):
    def test_embed_contiguous_and_split_digest_and_guards(self):
        pack, meta = cam_pack.build_camera_pack(_make_synthetic_camera_mbn())
        digest = bytes.fromhex(meta['pack_sha256'])

        # 1. Contiguous 32-byte digest pin.
        kernel = _make_synthetic_macho(digest, include_markers=True, split_digest=False)
        embedded, info = cam_embed.append_pack(kernel, pack, digest, required=True)
        self.assertEqual(info['segment'], '__CAM_FW')
        self.assertEqual(info['bytes'], len(pack))
        self.assertEqual(info['sha256'], meta['pack_sha256'])

        inspected = cam_embed.inspect_embedded(embedded)
        self.assertEqual(inspected['segment'], '__CAM_FW')
        self.assertEqual(inspected['pas_id'], 33)
        self.assertEqual(inspected['carveout_phys'], '0x9b300000')
        self.assertEqual(inspected['carveout_bytes'], 0x800000)
        self.assertEqual(inspected['sha256'], meta['pack_sha256'])

        # 2. LLVM 19+ 16-byte split constant-pool halves accepted.
        split_kernel = _make_synthetic_macho(digest, include_markers=True, split_digest=True)
        self.assertNotIn(digest, split_kernel)
        emb_split, info_split = cam_embed.append_pack(split_kernel, pack, digest, required=True)
        self.assertEqual(info_split['sha256'], meta['pack_sha256'])
        self.assertEqual(cam_embed.inspect_embedded(emb_split)['pas_id'], 33)

        # 3. Duplicate __CAM_FW rejected.
        with self.assertRaisesRegex(ValueError, 'already present'):
            cam_embed.append_pack(embedded, pack, digest, required=True)

        # 4. Signed kernel rejected.
        signed_kernel = _make_synthetic_macho(digest, include_markers=True, signed=True)
        with self.assertRaisesRegex(ValueError, 'Signed kernel'):
            cam_embed.append_pack(signed_kernel, pack, digest, required=True)

        # 5. Non-zero header slack rejected.
        dirty_slack = _make_synthetic_macho(digest, include_markers=True, zero_slack=False)
        with self.assertRaisesRegex(ValueError, 'No zero header space'):
            cam_embed.append_pack(dirty_slack, pack, digest, required=True)

        # 6. Missing digest/markers rejected when required=True, allowed when required=False.
        plain_kernel = _make_synthetic_macho(digest, include_markers=False)
        with self.assertRaisesRegex(ValueError, 'digest pin'):
            cam_embed.append_pack(plain_kernel, pack, digest, required=True)
        emb_plain, _ = cam_embed.append_pack(plain_kernel, pack, digest, required=False)
        self.assertEqual(cam_embed.inspect_embedded(emb_plain)['sha256'], meta['pack_sha256'])

        # 7. Missing runtime marker rejected even when digest is present.
        digest_only = bytearray(_make_synthetic_macho(digest, include_markers=False))
        digest_only[0x4200:0x4220] = digest
        with self.assertRaisesRegex(ValueError, 'runtime markers'):
            cam_embed.append_pack(bytes(digest_only), pack, digest, required=True)

    def test_pack_container_rejections(self):
        pack, meta = cam_pack.build_camera_pack(_make_synthetic_camera_mbn())
        digest = bytes.fromhex(meta['pack_sha256'])
        kernel = _make_synthetic_macho(digest, include_markers=True)

        # Wrong digest rejected.
        bad_digest = bytes([digest[0] ^ 0xFF]) + digest[1:]
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            cam_embed.append_pack(kernel, pack, bad_digest, required=False)

        # Bad magic rejected.
        bad_magic = bytearray(pack)
        bad_magic[0:8] = b'GVFWPK1\0'
        with self.assertRaisesRegex(ValueError, 'Invalid GCFWPK1'):
            cam_embed.append_pack(kernel, bytes(bad_magic), hashlib.sha256(bad_magic).digest(), required=False)

        # Wrong PAS ID rejected.
        bad_pas = bytearray(pack)
        struct.pack_into('<I', bad_pas, 20, 9)
        with self.assertRaisesRegex(ValueError, 'PAS ID must be 33'):
            cam_embed.append_pack(kernel, bytes(bad_pas), hashlib.sha256(bad_pas).digest(), required=False)

        # Wrong carveout phys rejected.
        bad_pa = bytearray(pack)
        struct.pack_into('<Q', bad_pa, 24, 0x9BB00000)
        with self.assertRaisesRegex(ValueError, 'carveout phys'):
            cam_embed.append_pack(kernel, bytes(bad_pa), hashlib.sha256(bad_pa).digest(), required=False)

        # Tampered header SHA-256 rejected.
        bad_hdr = bytearray(pack)
        bad_hdr[76] ^= 1
        with self.assertRaisesRegex(ValueError, 'header_sha256'):
            cam_embed.append_pack(kernel, bytes(bad_hdr), hashlib.sha256(bad_hdr).digest(), required=False)

        # Tampered payload SHA-256 rejected.
        bad_pay = bytearray(pack)
        bad_pay[4096 + 10] ^= 1
        with self.assertRaisesRegex(ValueError, 'payload_sha256'):
            cam_embed.append_pack(kernel, bytes(bad_pay), hashlib.sha256(bad_pay).digest(), required=False)

    def test_coexistence_with_vpu_fw_and_cli_metadata(self):
        c_pack, c_meta = cam_pack.build_camera_pack(_make_synthetic_camera_mbn())
        c_digest = bytes.fromhex(c_meta['pack_sha256'])

        # Build a minimal VPU pack so we can test __VPU_FW + __CAM_FW in one Mach-O.
        v_buf = bytearray(0x5100)
        phnum = 4
        hdr_bytes = 52 + phnum * 32
        vpu_pack.ELF32.pack_into(
            v_buf, 0,
            b'\x7fELF\x01\x01\x01' + b'\x00' * 9,
            2, 0x5E, 1, 0x0F500000, 52, 0, 0, 52, 32, phnum, 0, 0, 0,
        )
        rel = vpu_pack.PF_QCOM_RELOCATABLE
        for i, ph in enumerate([
            (0, 0, 0, 0, hdr_bytes, 0, 0x07000000, 0),
            (1, 0x1000, 0x0F500000, 0x0F500000, 4096, 4096, rel | 5, 4096),
            (1, 0, 0x0F510000, 0x0F510000, 0, 4096, rel | 6, 4096),
            (0, 0x5000, 0, 0, 256, 256, 0x02000000, 4096),
        ]):
            vpu_pack.PHDR32.pack_into(v_buf, 52 + i * 32, *ph)
        v_pack, v_meta = vpu_pack.build_vpu_pack(bytes(v_buf))
        v_digest = bytes.fromhex(v_meta['pack_sha256'])

        kernel = _make_synthetic_macho(
            c_digest,
            include_markers=True,
            extra_marker=b'GIULIA IRIS VPU: phase=idle\x00' + v_digest,
        )
        with_vpu, _ = vpu_embed.append_pack(kernel, v_pack, v_digest, required=True)
        with_both, c_info = cam_embed.append_pack(with_vpu, c_pack, c_digest, required=True)
        self.assertEqual(vpu_embed.inspect_embedded(with_both)['sha256'], v_meta['pack_sha256'])
        self.assertEqual(cam_embed.inspect_embedded(with_both)['sha256'], c_meta['pack_sha256'])
        self.assertEqual(c_info['segment'], '__CAM_FW')

        # CLI round-trip with --pin-header, metadata JSON, and --verify.
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            k_in = td_path / 'kernel.macho'
            k_out = td_path / 'kernel_cam.macho'
            p_path = td_path / 'camera_icp.pack'
            pin_path = td_path / 'cam_pin.h'
            k_in.write_bytes(with_vpu)
            k_in.with_suffix('.json').write_text(
                json.dumps({'output_sha256': hashlib.sha256(with_vpu).hexdigest(), 'boot_args_bytes': 736}),
                encoding='utf-8',
            )
            p_path.write_bytes(c_pack)
            pin_path.write_text(cam_pack.format_pin_header(c_pack), encoding='utf-8')

            subprocess.run(
                [sys.executable, str(SCRIPTS / 'embed-camera-firmware.py'),
                 '--kernel', str(k_in), '--pack', str(p_path), '--out', str(k_out),
                 '--pin-header', str(pin_path)],
                check=True, capture_output=True, text=True,
            )
            out_meta = json.loads(k_out.with_suffix('.json').read_text(encoding='utf-8'))
            self.assertEqual(out_meta['camera_firmware']['segment'], '__CAM_FW')
            self.assertEqual(out_meta['camera_firmware']['sha256'], c_meta['pack_sha256'])
            self.assertTrue(out_meta['camera_runtime_included'])
            self.assertEqual(out_meta['output_sha256'], hashlib.sha256(k_out.read_bytes()).hexdigest())

            verify_res = subprocess.run(
                [sys.executable, str(SCRIPTS / 'embed-camera-firmware.py'), '--verify', str(k_out)],
                check=True, capture_output=True, text=True,
            )
            verify_info = json.loads(verify_res.stdout)
            self.assertEqual(verify_info['pas_id'], 33)
            self.assertEqual(verify_info['sha256'], c_meta['pack_sha256'])

    def test_real_stock_ace5_camera_icp_pin_and_embed_end_to_end(self):
        stock_cam = _find_stock_cam_mbn()
        if stock_cam is None:
            self.skipTest('Local stock Ace 5 CAMERA_ICP.mbn not present on this host')

        pack, meta = cam_pack.build_camera_pack(
            stock_cam.read_bytes(),
            expected_mbn_sha256=cam_pack.STOCK_CAMERA_ICP_SHA256,
        )
        self.assertEqual(len(pack), EXPECTED_STOCK_CAM_PACK_BYTES)
        self.assertEqual(meta['pack_sha256'], EXPECTED_STOCK_CAM_PACK_SHA256)

        digest = bytes.fromhex(meta['pack_sha256'])
        kernel = _make_synthetic_macho(digest, include_markers=True, split_digest=True)
        embedded, info = cam_embed.append_pack(kernel, pack, digest, required=True)
        self.assertEqual(info['bytes'], EXPECTED_STOCK_CAM_PACK_BYTES)
        self.assertEqual(info['sha256'], EXPECTED_STOCK_CAM_PACK_SHA256)
        inspected = cam_embed.inspect_embedded(embedded)
        self.assertEqual(inspected['pas_id'], 33)
        self.assertEqual(inspected['carveout_phys'], '0x9b300000')
        self.assertEqual(inspected['sha256'], EXPECTED_STOCK_CAM_PACK_SHA256)


if __name__ == '__main__':
    unittest.main()
